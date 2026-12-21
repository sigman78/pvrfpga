// Pass 2B's first half for one tile: for each of its 1,024 pixels, the
// triangle that is visible there (Pass 2A's tag), that triangle's shading record,
// and from it the pixel's values, handed to the pixel pipeline
// (rtl/shade/shade_pipe.sv).
//
// What comes out is sim/ref_model/pipeline.cpp, Shade::tile ("way B"): one
// pass over the tile's pixels in order, whatever triangle each belongs to.
//
// The records. A shading record is 40 words that matter (sim/ref_model/
// format.hpp: six planes of start, per pixel across and per pixel down; the
// modes; the texture). The last 16 used are kept here (the record cache), with the triangles'
// numbers beside them. A pixel whose triangle is not among them waits while
// the record is fetched from the memory into the entry of the oldest.
//
// A pixel's value on a plane is start + across * x + down * y, with x and y
// the pixel's screen position: two multiplications a plane, in every
// clock, modulo 2**32. (The model has the start moved to the tile's origin
// first; modulo 2**32 that is the same number.)
//
// A pixel that no triangle covers goes the same way with the background's
// colour and no modes.
//
// Stages, each with a pixel for a clock. Only W waits (while its record is
// fetched, or the pipeline is full), and U behind it. Before it the pixels collect in a short
// queue, and A sends a new one only while that queue has room for all that
// are on their way to it; behind it they go into another queue in front of
// the pixel pipeline, and W lets one go on only while that has room. (A
// "wait" passed back through every stage in one clock was the design's
// slowest path, twice.)
//
//   A   the pixel's number goes to Pass 2A's memories
//   B   the memories' words are there (a block RAM's word comes late in the
//       clock: nothing but a register follows it)
//   C   they are in registers: the pixel's tag and depth chosen of the four
//   T   the tag in a register, into the first queue
//   U   compared with the 16 kept
//   W   which record, or wait: the stage that decides
//   R   that record, read
//   M   the multiplications
//   S   the products, in halves of 16 bits
//   V   the halves put together
//   P   the sums: what the pixel pipeline takes, into the queue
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
    output logic                 px_trilinear,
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
    logic [RW-1:0]  cache [KEPT];
    logic [11:0]    key [KEPT];
    logic [KEPT-1:0] there;
    logic [3:0]     oldest;                         // the entry the next record goes to

    logic           cache_we;
    logic [RW-1:0]  in_words;                       // a record on its way in, first word lowest

    always_ff @(posedge clk) if (cache_we) cache[oldest] <= in_words;

    // ---- the stages -----------------------------------------------------------------
    logic        a_valid;          // A: a pixel's number is at the memories
    logic [9:0]  a_id;
    logic [10:0] a_next;           // the next pixel to send; 1024: none

    logic        b_valid;          // B: the memories' word is the pixel's
    logic [9:0]  b_id;

    logic        c_valid;          // C: the memories' registers hold the pixel's
    logic [9:0]  c_id;

    logic        t_valid;          // T
    logic [9:0]  t_id;
    logic [11:0] t_tag;
    logic [15:0] t_depth;

    logic        f_valid;          // the first queue's pixel
    logic [9:0]  f_id;
    logic [11:0] f_tag;
    logic [15:0] f_depth;

    logic            u_valid;      // U
    logic [9:0]      u_id;
    logic [11:0]     u_tag;
    logic [15:0]     u_depth;
    logic [KEPT-1:0] u_match;      // which of the records kept is the pixel's
    logic            u_none;       // no triangle covers it

    logic            w_valid;      // W
    logic [9:0]      w_id;
    logic [11:0]     w_tag;
    logic [15:0]     w_depth;
    logic            w_none;
    logic            w_ok;         // it needs no record, or its record is kept
    logic [3:0]      w_which;      // that record
    logic            same;         // U's pixel is of W's triangle (a clock ago)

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
    logic [25:0]   s_xl [6], s_yl [6];     // the lower 16 bits times x, times y
    logic [15:0]   s_xh [6], s_yh [6];     // the upper 16 bits' products, as far as they count

    logic          v_valid;        // V
    logic [9:0]    v_id;
    logic [15:0]   v_depth;
    logic          v_none;
    logic [31:0]   v_start [6];
    logic [31:0]   v_px [6], v_py [6];
    /* verilator lint_off UNUSEDSIGNAL */
    logic [63:0]   v_modes;
    /* verilator lint_on UNUSEDSIGNAL */
    /* verilator lint_off UNUSEDSIGNAL */
    logic [63:0]   s_modes;        // fields 18 and 19
    /* verilator lint_on UNUSEDSIGNAL */

    typedef enum logic [1:0] {F_IDLE, F_READ, F_WRITE, F_KEY} fetch_t;
    fetch_t      fstate;

    logic [KEPT-1:0] match;        // the first queue's tag against the keys
    logic [3:0]      which;        // U's record, if any
    always_comb begin
        which = 4'd0;
        for (int j = 0; j < KEPT; j++) begin
            match[j] = there[j] && key[j] == f_tag;
            if (u_match[j]) which = 4'(j);
        end
    end
    wire miss = w_valid && !w_ok;

    // A, B, T and U take a pixel when they are empty or their own goes on in
    // this clock (`_go`); U's goes on once its record is among those kept and
    // the queue has room.
    localparam int unsigned QUEUE = 16;
    logic [4:0] on_the_way;                 // pixels past T that the pipeline has not taken
    logic       room;                       // on_the_way != QUEUE, in a register of its own
    wire        w_go   = w_ok && room;      // W's pixel goes on
    wire        w_load = !w_valid || w_go;
    // U takes the first queue's pixel. It is never empty with a pixel to take
    // in the clock a fetched record is put among those kept (a fetch is 40
    // words long, and all there is to take has come to a stand long before):
    // so no pixel is compared with a key in the clock that key changes. That
    // is asserted below; a pixel already in U then is seen to there as well.
    wire        u_load = !u_valid || w_load;

    // The first queue: pixels with their tag and depth.
    localparam int unsigned FRONT = 8;
    logic [3:0]  ahead;                     // pixels sent by A that U has not taken

    /* verilator lint_off PINCONNECTEMPTY */
    fifo_sync #(.WIDTH(10 + 12 + 16), .DEPTH(FRONT)) u_front (
        .clk, .rst,
        .in_data  ({t_id, t_tag, t_depth}),
        .in_valid (t_valid),
        .in_ready (),                       // always, by `ahead`
        .out_data ({f_id, f_tag, f_depth}),
        .out_valid(f_valid),
        .out_ready(u_load)
    );
    /* verilator lint_on PINCONNECTEMPTY */

    wire send = !a_next[10] && ahead != 4'(FRONT);

    // P, and the queue.
    typedef struct packed {
        logic [9:0]      id;
        logic [15:0]     depth;
        logic [2:0][9:0] rgb;
        logic [31:0]     s, t, q;
        logic [15:0]     lod;
        logic            texture, filter, mip, trilinear, fog, dither, tex_levels;
        logic [AW-1:0]   tex_base;
        logic [3:0]      tex_nu, tex_nv;
    } pixel_t;

    logic   p_valid;
    pixel_t p, px;

    /* verilator lint_off PINCONNECTEMPTY */
    fifo_sync #(.WIDTH($bits(pixel_t)), .DEPTH(QUEUE)) u_queue (
        .clk, .rst,
        .in_data  (p),
        .in_valid (p_valid),
        .in_ready (),                       // always, by `room`
        .out_data (px),
        .out_valid(px_valid),
        .out_ready(px_ready)
    );
    /* verilator lint_on PINCONNECTEMPTY */

    assign px_id         = px.id;
    assign px_x          = px.id[1:0];
    assign px_y          = px.id[6:5];
    assign px_depth      = px.depth;
    assign px_rgb        = px.rgb;
    assign px_s          = px.s;
    assign px_t          = px.t;
    assign px_q          = px.q;
    assign px_lod        = px.lod;
    assign px_texture    = px.texture;
    assign px_filter     = px.filter;
    assign px_mip        = px.mip;
    assign px_trilinear  = px.trilinear;
    assign px_fog        = px.fog;
    assign px_dither     = px.dither;
    assign px_tex_levels = px.tex_levels;
    assign px_tex_base   = px.tex_base;
    assign px_tex_nu     = px.tex_nu;
    assign px_tex_nv     = px.tex_nv;

    // (A pixel taken by the pipeline is taken off the count a clock late:
    // the count is then never too low, and "taken" need not get through an
    // adder in the clock it is worked out.)
    logic taken;
    always_ff @(posedge clk) begin
        taken <= px_valid && px_ready && !rst;
        if (rst) begin
            on_the_way <= 5'd0;
            room       <= 1'b1;
        end else begin
            on_the_way <= on_the_way + 5'(w_valid && w_go) - 5'(taken);
            room       <= (on_the_way + 5'(w_valid && w_go) - 5'(taken)) != 5'(QUEUE);
        end
    end

    assign rd_x  = a_id[4:0];
    assign rd_y  = a_id[9:5];

    // ---- fetching a record ------------------------------------------------------------
    logic [5:0]  asked, got;

    // The record's entry may be written while no pixel behind T still has to
    // read its record from the cache: R is the only such stage.
    assign cache_we = (fstate == F_WRITE);

    // The pixel's screen position, in registers of M's own: the tile's
    // column and row come from the sequencer, a long way off.
    logic [9:0] screen_x;
    logic [8:0] screen_y;

    always_ff @(posedge clk) begin
        // A, B, C, T: nothing waits here.
        a_valid <= send;
        a_id    <= a_next[9:0];
        if (send) a_next <= a_next + 11'd1;
        b_valid <= a_valid;
        b_id    <= a_id;
        c_valid <= b_valid;
        c_id    <= b_id;
        t_valid <= c_valid;
        t_id    <= c_id;
        t_tag   <= rd_tag;
        t_depth <= rd_depth;
        ahead   <= ahead + 4'(send) - 4'(f_valid && u_load);
        // U
        if (u_load) begin
            u_valid <= f_valid;
            u_id    <= f_id;
            u_tag   <= f_tag;
            u_depth <= f_depth;
            u_match <= match;
            u_none  <= (f_tag == 12'hFFF);
        end else if (w_load) begin
            u_valid <= 1'b0;
        end
        same <= (u_tag == w_tag);
        // W
        if (w_load) begin
            w_valid <= u_valid;
            w_id    <= u_id;
            w_tag   <= u_tag;
            w_depth <= u_depth;
            w_none  <= u_none;
            w_ok    <= u_none || (u_match != '0);
            w_which <= which;
        end
        // R
        r_valid <= w_valid && w_go;
        r_id    <= w_id;
        r_depth <= w_depth;
        r_none  <= w_none;
        r_which <= w_which;
        // M
        m_valid <= r_valid;
        m_id    <= r_id;
        screen_x <= {tx, r_id[4:0]};
        screen_y <= {ty, r_id[9:5]};
        m_depth <= r_depth;
        m_none  <= r_none;
        m_rec   <= cache[r_which];
        // S
        begin
            s_valid <= m_valid;
            s_id    <= m_id;
            s_depth <= m_depth;
            s_none  <= m_none;
            for (int i = 0; i < 6; i++) begin
                s_start[i] <= m_rec[96 * i +: 32];
                s_xl[i]    <= m_rec[96 * i + 32 +: 16] * 26'(screen_x);
                s_xh[i]    <= 16'(m_rec[96 * i + 48 +: 16] * 26'(screen_x));
                s_yl[i]    <= m_rec[96 * i + 64 +: 16] * 26'(screen_y);
                s_yh[i]    <= 16'(m_rec[96 * i + 80 +: 16] * 26'(screen_y));
            end
            s_modes <= m_rec[32 * 18 +: 64];
        end
        // V
        v_valid <= s_valid;
        v_id    <= s_id;
        v_depth <= s_depth;
        v_none  <= s_none;
        v_modes <= s_modes;
        for (int i = 0; i < 6; i++) begin
            v_start[i] <= s_start[i];
            v_px[i]    <= 32'(s_xl[i]) + {s_xh[i], 16'd0};
            v_py[i]    <= 32'(s_yl[i]) + {s_yh[i], 16'd0};
        end
        // P
        begin
            logic [31:0] value [6];
            for (int i = 0; i < 6; i++) value[i] = v_start[i] + v_px[i] + v_py[i];
            p_valid <= v_valid;
            p.id    <= v_id;
            p.depth <= v_depth;
            if (v_none) begin
                p.rgb     <= {{2'b00, background[15:11], background[15:13]}, {2'b00, background[10:5], background[10:9]},
                              {2'b00, background[4:0], background[4:2]}};
                p.texture <= 1'b0;
                p.fog     <= 1'b0;
                p.dither  <= 1'b0;
            end else begin
                p.rgb     <= {value[0][25:16], value[1][25:16], value[2][25:16]};
                p.texture <= v_modes[16];
                p.fog     <= v_modes[20];
                p.dither  <= v_modes[21];
            end
            p.s          <= value[3];
            p.t          <= value[4];
            p.q          <= value[5];
            p.lod        <= v_modes[15:0];
            p.filter     <= v_modes[17];
            p.mip        <= v_modes[18];
            p.trilinear        <= v_modes[19] && v_modes[16] && v_modes[18] && v_modes[22] && !v_none;   // as the pipeline asks
            p.tex_levels <= v_modes[22];
            p.tex_base   <= v_modes[32 +: AW];
            p.tex_nu     <= v_modes[56 +: 4];
            p.tex_nv     <= v_modes[60 +: 4];
        end

        // Fetching: 40 words into the oldest entry.
        unique case (fstate)
            F_IDLE: begin
                if (miss) begin
                    req_valid <= 1'b1;
                    req_addr  <= shade_base + AW'({w_tag, 6'd0});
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
            // The record goes into its entry, and in the next clock the entry
            // gets its key. By now R has long been empty (W has waited for at
            // least 40 clocks), and U and W hold what they held: asserted below.
            F_WRITE: fstate <= F_KEY;
            F_KEY: begin
                key[oldest]   <= w_tag;
                w_which       <= oldest;
                w_ok          <= 1'b1;
                // The pixel behind was compared with the key that goes.
                u_match[oldest] <= same;
                there[oldest] <= 1'b1;
                oldest        <= oldest + 4'd1;
                fstate        <= F_IDLE;
            end
        endcase

        if (start) a_next <= 11'd0;

        if (forget) there <= '0;

        if (rst) begin
            a_valid   <= 1'b0;
            a_next    <= 11'd1024;
            ahead     <= 4'd0;
            b_valid   <= 1'b0;
            c_valid   <= 1'b0;
            t_valid   <= 1'b0;
            u_valid   <= 1'b0;
            w_valid   <= 1'b0;
            r_valid   <= 1'b0;
            m_valid   <= 1'b0;
            s_valid   <= 1'b0;
            v_valid   <= 1'b0;
            p_valid   <= 1'b0;
            req_valid <= 1'b0;
            there     <= '0;
            oldest    <= 4'd0;
            fetches   <= 32'd0;
            fstate    <= F_IDLE;
        end
    end

    assign busy = !a_next[10] || (ahead != 4'd0) || u_valid || w_valid || r_valid || m_valid || s_valid || v_valid || p_valid || px_valid || taken
                  || (on_the_way != 5'd0) || (fstate != F_IDLE);
`ifndef SYNTHESIS
    always_ff @(posedge clk) begin
        if (!rst && (fstate == F_WRITE || fstate == F_KEY)) begin
            assert (!r_valid)
                else $error("tile_shade: a record written while a pixel reads the cache");
            assert (!(f_valid && u_load))
                else $error("tile_shade: a pixel compared with a key in the clock it changes");
            assert (same == (u_tag == w_tag))
                else $error("tile_shade: U or W changed while a record was written");
        end
    end
`endif
endmodule
