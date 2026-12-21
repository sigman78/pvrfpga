// Pass 1, the binner: which triangles touch which tile.
//
// What it does is sim/ref_model/pipeline.cpp, Binner::run. For every triangle
// of the frame, in order, it reads the first four words of its record (the
// bounding box in pixels: sim/ref_model/format.hpp) and adds the triangle's
// number to the list of every tile that the box touches. A tile is 32 x 32
// pixels, the screen 20 x 15 of them.
//
// A tile's list is LIST_LEN words of the memory, at
// list_base + tile * LIST_LEN; how many of them are used is kept here, in a
// small memory that the tile pass reads (`cnt_*`). A triangle that finds a
// list full is left out of that tile and counted (`dropped`).
//
// Clocks: 300 to empty the counts, then for a triangle four words read and,
// for each tile, a word written: four clocks and the memory's time.
module tile_binner #(
    parameter int unsigned AW        = 24,
    parameter int unsigned LIST_BITS = 9,           // a list has 2**LIST_BITS entries

    localparam int unsigned TILES = 300
) (
    input  logic                 clk,
    input  logic                 rst,        // synchronous, active high

    input  logic                 start,      // one clock, not while busy
    output logic                 busy,
    input  logic [11:0]          triangles,  // how many records there are
    input  logic [AW-1:0]        geom_base,  // record n is at geom_base + 32 n
    input  logic [AW-1:0]        list_base,
    output logic [15:0]          dropped,    // list entries left out, since `start`

    // How long a tile's list is: one clock after the tile's number.
    input  logic [8:0]           cnt_tile,
    output logic [LIST_BITS:0]   cnt_value,

    output logic                 req_valid,
    input  logic                 req_ready,
    output logic                 req_write,
    output logic [AW-1:0]        req_addr,
    output logic [15:0]          req_wdata,
    input  logic                 rsp_valid,
    /* verilator lint_off UNUSEDSIGNAL */
    input  logic [15:0]          rsp_rdata
    /* verilator lint_on UNUSEDSIGNAL */
);
    typedef enum logic [3:0] {S_IDLE, S_CLEAR, S_ASK, S_WAIT, S_BOX, S_READ, S_HERE, S_GOT, S_WRITE, S_NEXT} state_t;
    state_t state;

    logic [LIST_BITS:0] counts [TILES];
    logic               cnt_we;
    logic [8:0]         cnt_waddr;
    logic [LIST_BITS:0] cnt_wdata;
    logic [8:0]         cnt_raddr;
    logic [LIST_BITS:0] cnt_now;      // the tile's count, out of the memory's register into one more

    always_ff @(posedge clk) begin
        if (cnt_we) counts[cnt_waddr] <= cnt_wdata;
        cnt_value <= counts[cnt_raddr];
    end

    logic [11:0] n;            // the triangle
    logic [1:0]  asked, got;   // words of its record
    logic [9:0]  box [4];      // xmin, xmax, ymin, ymax
    logic [4:0]  tx, tx0, tx1;
    logic [3:0]  ty, ty1;
    logic [8:0]  tile;         // ty * 20 + tx
    logic [8:0]  row_tile;     // ty * 20 + tx0
    logic [8:0]  clear_at;

    wire [LIST_BITS:0] full = (LIST_BITS + 1)'(1) << LIST_BITS;

    assign cnt_raddr = (state == S_IDLE) ? cnt_tile : tile;
    assign busy      = (state != S_IDLE);

    always_comb begin
        cnt_we    = 1'b0;
        cnt_waddr = tile;
        cnt_wdata = cnt_now + (LIST_BITS + 1)'(1);
        if (state == S_CLEAR) begin
            cnt_we    = 1'b1;
            cnt_waddr = clear_at;
            cnt_wdata = '0;
        end else if (state == S_GOT && cnt_now != full) begin
            cnt_we = 1'b1;
        end
    end

    always_ff @(posedge clk) begin
        unique case (state)
            S_IDLE: ;
            S_CLEAR: begin
                clear_at <= clear_at + 9'd1;
                if (clear_at == 9'(TILES - 1)) state <= S_ASK;
            end
            // The record's first four words.
            S_ASK: begin
                if (n == triangles) begin
                    state <= S_IDLE;
                end else begin
                    req_valid <= 1'b1;
                    req_write <= 1'b0;
                    req_addr  <= geom_base + AW'({n, 5'd0});
                    asked     <= 2'd0;
                    got       <= 2'd0;
                    state     <= S_WAIT;
                end
            end
            S_WAIT: begin
                if (req_valid && req_ready) begin
                    asked    <= asked + 2'd1;
                    req_addr <= req_addr + AW'(1);
                    if (asked == 2'd3) req_valid <= 1'b0;
                end
                if (rsp_valid) begin
                    box[got] <= rsp_rdata[9:0];
                    got      <= got + 2'd1;
                    if (got == 2'd3) state <= S_BOX;
                end
            end
            // The tiles the box touches; none if the box is not one.
            S_BOX: begin
                tx0      <= box[0][9:5];
                tx       <= box[0][9:5];
                tx1      <= (box[1][9:5] > 5'd19) ? 5'd19 : box[1][9:5];
                ty       <= box[2][8:5];
                ty1      <= (box[3][9:5] > 5'd14) ? 4'd14 : box[3][8:5];
                // (20 times the row as 16 times and 4 times: no multiplier.)
                tile     <= {1'b0, box[2][8:5], 4'd0} + {3'd0, box[2][8:5], 2'd0} + 9'(box[0][9:5]);
                row_tile <= {1'b0, box[2][8:5], 4'd0} + {3'd0, box[2][8:5], 2'd0} + 9'(box[0][9:5]);
                if (box[0] > box[1] || box[2] > box[3] || box[0][9:5] > 5'd19 || box[2][9:5] > 5'd14) begin
                    n     <= n + 12'd1;
                    state <= S_ASK;
                end else begin
                    state <= S_READ;
                end
            end
            S_READ: state <= S_HERE;      // the tile's count is asked for
            S_HERE: begin                 // and here it is
                cnt_now <= cnt_value;
                state   <= S_GOT;
            end
            S_GOT: begin
                if (cnt_now != full) begin
                    req_valid <= 1'b1;
                    req_write <= 1'b1;
                    req_addr  <= list_base + AW'({tile, LIST_BITS'(0)}) + AW'(cnt_now);
                    req_wdata <= {4'd0, n};
                    state     <= S_WRITE;
                end else begin
                    dropped <= dropped + 16'd1;
                    state   <= S_NEXT;
                end
            end
            S_WRITE: begin
                if (req_ready) begin
                    req_valid <= 1'b0;
                    state     <= S_NEXT;
                end
            end
            S_NEXT: begin
                if (tx != tx1) begin
                    tx    <= tx + 5'd1;
                    tile  <= tile + 9'd1;
                    state <= S_READ;
                end else if (ty != ty1) begin
                    ty       <= ty + 4'd1;
                    tx       <= tx0;
                    tile     <= row_tile + 9'd20;
                    row_tile <= row_tile + 9'd20;
                    state    <= S_READ;
                end else begin
                    n     <= n + 12'd1;
                    state <= S_ASK;
                end
            end
            default: state <= S_IDLE;
        endcase

        if (start) begin
            n        <= 12'd0;
            clear_at <= 9'd0;
            dropped  <= 16'd0;
            state    <= S_CLEAR;
        end

        if (rst) begin
            state     <= S_IDLE;
            req_valid <= 1'b0;
        end
    end
endmodule
