// Pass 2B's first half for one tile: for each of its 1,024 pixels, the
// triangle that shows there (Pass 2A's tag), that triangle's second record,
// and from it the pixel's values, handed to the pixel pipeline
// (rtl/shade/shade_pipe.sv).
//
// What comes out is sim/ref_model/pipeline.cpp, Shade::tile ("way B"): one
// pass over the tile's pixels in order, whatever triangle each belongs to.
//
// The records. A second record is 40 words that matter (sim/ref_model/
// format.hpp: six planes of start, per pixel across and per pixel down; the
// modes; the texture). The last 16 used are kept here, with the triangles'
// numbers beside them. A pixel whose triangle is not among them waits while
// the record is fetched from the memory into the place of the oldest.
//
// A pixel's value on a plane is start + across * x + down * y, with x and y
// the pixel's place on the screen: two multiplications a plane, in every
// clock, modulo 2**32. (The model has the start moved to the tile's corner
// first; modulo 2**32 that is the same number.)
//
// A pixel that no triangle covers goes the same way with the background's
// colour and no modes.
//
// Stages, each with a pixel for a clock unless the next is full:
//
//   A   the pixel's number goes to Pass 2A's memories
//   T   its tag and depth are there; which of the 16 records (or wait)
//   R   that record, read
//   M   the multiplications
//   S   the sums: what the pixel pipeline takes
module tile_shade #(
    parameter int unsigned AW = 24
) (
    input  logic                 clk,
    input  logic                 rst,        // synchronous, active high

    input  logic                 start,      // one clock, not while busy
    output logic                 busy,       // until the last pixel has been taken
    input  logic [4:0]           tx,
    input  logic [3:0]           ty,
    input  logic [AW-1:0]        shade_base, // record n is at shade_base + 64 n
    input  logic [15:0]          background,
    input  logic                 forget,     // one clock, while not busy: the records kept are no longer valid
    output logic [31:0]          fetches,    // records fetched, since reset

    // Pass 2A's memories.
    output logic                 rd_en,
    output logic [4:0]           rd_x,
    output logic [4:0]           rd_y,
    input  logic [11:0]          rd_tag,
    input  logic [15:0]          rd_depth,

    // To the pixel pipeline.
    output logic                 px_valid,
    input  logic                 px_ready,
    output logic [9:0]           px_id,
    output logic [1:0]           px_x,
    output logic [1:0]           px_y,
    output logic [15:0]          px_depth,
    output logic [2:0][9:0]      px_rgb,
    output logic [31:0]          px_s,
    output logic [31:0]          px_t,
    output logic [31:0]          px_q,
    output logic [15:0]          px_lod,
    output logic                 px_texture,
    output logic                 px_filter,
    output logic                 px_mip,
    output logic                 px_two,
    output logic                 px_fog,
    output logic                 px_dither,
    output logic [AW-1:0]        px_tex_base,
    output logic [3:0]           px_tex_nu,
    output logic [3:0]           px_tex_nv,
    output logic                 px_tex_levels,

    output logic                 req_valid,  // reads only
    input  logic                 req_ready,
    output logic [AW-1:0]        req_addr,
    input  logic                 rsp_valid,
    input  logic [15:0]          rsp_rdata
);
    localparam int unsigned FIELDS = 20;            // of a record, 32 bits each
    localparam int unsigned RW     = 32 * FIELDS;
    localparam int unsigned KEPT   = 16;

    // ---- the records kept -----------------------------------------------------------
    logic [RW-1:0]  store [KEPT];
    logic [11:0]    key [KEPT];
    logic [KEPT-1:0] there;
    logic [3:0]     oldest;                         // the place the next record goes to

    logic           store_we;
    logic [RW-1:0]  in_words;                       // a record on its way in, first word lowest

    always_ff @(posedge clk) if (store_we) store[oldest] <= in_words;

    // ---- the stages -----------------------------------------------------------------
    logic        a_valid;          // A: a pixel's number is at the memories
    logic [9:0]  a_id;
    logic        a_more;           // there are pixels left to send

    logic        t_valid;          // T
    logic [9:0]  t_id;

    logic        r_valid;          // R: which record
    logic [9:0]  r_id;
    logic [15:0] r_depth;
    logic        r_none;
    logic [3:0]  r_which;

    logic          m_valid;        // M: the record
    logic [9:0]    m_id;
    logic [15:0]   m_depth;
    logic          m_none;
    /* verilator lint_off UNUSEDSIGNAL */
    logic [RW-1:0] m_rec;
    /* verilator lint_on UNUSEDSIGNAL */

    logic          s_valid;        // S: the products
    logic [9:0]    s_id;
    logic [15:0]   s_depth;
    logic          s_none;
    logic [31:0]   s_start [6];
    logic [31:0]   s_px [6], s_py [6];
    /* verilator lint_off UNUSEDSIGNAL */
    logic [63:0]   s_modes;        // fields 18 and 19
    /* verilator lint_on UNUSEDSIGNAL */

    // Which of the records kept is the pixel's.
    logic [KEPT-1:0] match;
    logic [3:0]      which;
    always_comb begin
        which = 4'd0;
        for (int j = 0; j < KEPT; j++) begin
            match[j] = there[j] && key[j] == rd_tag;
            if (match[j]) which = 4'(j);
        end
    end
    wire none = (rd_tag == 12'hFFF);
    wire miss = t_valid && !none && match == '0;

    // A stage takes a pixel when it is empty or its own goes on in this clock
    // (`_go`); T's goes on only once its record is among those kept.
    wire p_go = !px_valid || px_ready;
    wire s_go = !s_valid || p_go;
    wire m_go = !m_valid || s_go;
    wire r_go = !r_valid || m_go;
    wire t_go = r_go && !miss;
    wire a_go = !t_valid || t_go;

    assign rd_en = a_go;
    assign rd_x  = a_id[4:0];
    assign rd_y  = a_id[9:5];

    // ---- fetching a record ------------------------------------------------------------
    typedef enum logic [1:0] {F_IDLE, F_READ, F_WRITE} fetch_t;
    fetch_t      fstate;
    logic [5:0]  asked, got;

    // The record's place may be written while no pixel behind T still has to
    // read its record from the store: R is the only such stage.
    assign store_we = (fstate == F_WRITE) && !r_valid;

    wire [9:0] screen_x = {tx, m_id[4:0]};
    wire [8:0] screen_y = {ty, m_id[9:5]};

    always_ff @(posedge clk) begin
        // A
        if (a_go) begin
            a_valid <= a_more;
            if (a_more) begin
                a_id   <= a_id + 10'd1;
                a_more <= (a_id != 10'd1022);
            end
        end
        // T: the memories' words are there one clock after the number, and
        // stay while rd_en is low.
        if (a_go) begin
            t_valid <= a_valid;
            t_id    <= a_id;
        end else if (t_go) begin
            t_valid <= 1'b0;
        end
        // R
        if (r_go) begin
            r_valid <= t_valid && t_go;
            r_id    <= t_id;
            r_depth <= rd_depth;
            r_none  <= none;
            r_which <= which;
        end
        // M
        if (m_go) begin
            m_valid <= r_valid;
            m_id    <= r_id;
            m_depth <= r_depth;
            m_none  <= r_none;
            m_rec   <= store[r_which];
        end
        // S
        if (s_go) begin
            s_valid <= m_valid;
            s_id    <= m_id;
            s_depth <= m_depth;
            s_none  <= m_none;
            for (int i = 0; i < 6; i++) begin
                s_start[i] <= m_rec[96 * i +: 32];
                s_px[i]    <= m_rec[96 * i + 32 +: 32] * 32'(screen_x);
                s_py[i]    <= m_rec[96 * i + 64 +: 32] * 32'(screen_y);
            end
            s_modes <= m_rec[32 * 18 +: 64];
        end
        // To the pipeline.
        if (p_go) begin
            logic [31:0] value [6];
            for (int i = 0; i < 6; i++) value[i] = s_start[i] + s_px[i] + s_py[i];
            px_valid <= s_valid;
            px_id    <= s_id;
            px_x     <= s_id[1:0];
            px_y     <= s_id[6:5];
            px_depth <= s_depth;
            if (s_none) begin
                px_rgb        <= {{2'b00, background[15:11], background[15:13]}, {2'b00, background[10:5], background[10:9]},
                                  {2'b00, background[4:0], background[4:2]}};
                px_texture    <= 1'b0;
                px_fog        <= 1'b0;
                px_dither     <= 1'b0;
            end else begin
                px_rgb        <= {value[0][25:16], value[1][25:16], value[2][25:16]};
                px_texture    <= s_modes[16];
                px_fog        <= s_modes[20];
                px_dither     <= s_modes[21];
            end
            px_s          <= value[3];
            px_t          <= value[4];
            px_q          <= value[5];
            px_lod        <= s_modes[15:0];
            px_filter     <= s_modes[17];
            px_mip        <= s_modes[18];
            px_two        <= s_modes[19];
            px_tex_levels <= s_modes[22];
            px_tex_base   <= s_modes[32 +: AW];
            px_tex_nu     <= s_modes[56 +: 4];
            px_tex_nv     <= s_modes[60 +: 4];
        end

        // Fetching: 40 words into the oldest place.
        unique case (fstate)
            F_IDLE: begin
                if (miss) begin
                    req_valid <= 1'b1;
                    req_addr  <= shade_base + AW'({rd_tag, 6'd0});
                    asked     <= 6'd0;
                    got       <= 6'd0;
                    fetches   <= fetches + 32'd1;
                    fstate    <= F_READ;
                end
            end
            F_READ: begin
                if (req_valid && req_ready) begin
                    asked    <= asked + 6'd1;
                    req_addr <= req_addr + AW'(1);
                    if (asked == 6'(2 * FIELDS - 1)) req_valid <= 1'b0;
                end
                if (rsp_valid) begin
                    in_words <= {rsp_rdata, in_words[RW-1:16]};
                    got      <= got + 6'd1;
                    if (got == 6'(2 * FIELDS - 1)) fstate <= F_WRITE;
                end
            end
            F_WRITE: begin
                if (store_we) begin
                    key[oldest]   <= rd_tag;
                    there[oldest] <= 1'b1;
                    oldest        <= oldest + 4'd1;
                    fstate        <= F_IDLE;
                end
            end
            default: fstate <= F_IDLE;
        endcase

        if (start) begin
            a_valid <= 1'b1;
            a_id    <= 10'd0;
            a_more  <= 1'b1;
        end

        if (forget) there <= '0;

        if (rst) begin
            a_valid   <= 1'b0;
            a_more    <= 1'b0;
            t_valid   <= 1'b0;
            r_valid   <= 1'b0;
            m_valid   <= 1'b0;
            s_valid   <= 1'b0;
            px_valid  <= 1'b0;
            req_valid <= 1'b0;
            there     <= '0;
            oldest    <= 4'd0;
            fetches   <= 32'd0;
            fstate    <= F_IDLE;
        end
    end

    assign busy = a_valid || a_more || t_valid || r_valid || m_valid || s_valid || px_valid || (fstate != F_IDLE);
endmodule
