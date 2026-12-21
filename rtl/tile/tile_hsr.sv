// Pass 2A, hidden surface removal for one tile: which triangle is visible at each
// of its 1,024 pixels.
//
// What it does is sim/ref_model/pipeline.cpp, Hsr. The tile's depths and
// tags (a triangle's number; 0xFFF: none) are kept in four memories of 256
// entries, one for each of the four pixels of a 2 x 2 quad: a quad's pixels
// are then read, compared and written in one clock.
//
//   1. The tile's list is read from the memory into a small one here, in one
//      run of reads; the depths are set to the farthest and the tags to
//      "none" meanwhile (256 clocks).
//   2. For each entry, the triangle's record is fetched: 22 words (three
//      edge functions, the depth plane, the bounding box). The next record
//      is fetched while the one before is walked.
//   3. The walk: the part of the bounding box in this tile, a quad a clock.
//      An edge function's value at a pixel is its value at pixel (0, 0) plus
//      16 A x + 16 B y; four clocks of set-up take it to the walk's first
//      pixel (multiplications by a pixel number), after that only additions.
//      A pixel is inside if all three are not negative. Its depth is stepped
//      the same way. Nearer than what the memory has: depth and tag are
//      written. (Of two at the same depth the first stays.)
//
// A quad's read and its write are two clocks apart (the memories' words come
// late in their clock and go into registers first), a triangle visits each
// quad once, and the next triangle's set-up takes longer than that: so no
// read meets a write on its way.
//
// Afterwards Pass 2B reads the memories through `rd_*`.
module tile_hsr #(
    parameter int unsigned AW        = 24,
    parameter int unsigned LIST_BITS = 9
) (
    input  logic                 clk,
    input  logic                 rst,        // synchronous, active high

    input  logic                 start,      // one clock, not while busy
    output logic                 busy,
    input  logic [4:0]           tx,         // the tile; these hold while busy
    input  logic [3:0]           ty,
    input  logic [LIST_BITS:0]   entries,    // how long its list is
    input  logic [AW-1:0]        list_addr,  // where the list is
    input  logic [AW-1:0]        geom_base,

    // For Pass 2B, while not busy: a pixel's tag and depth, two clocks after
    // its position: one for the memories, one for the registers their words go
    // into (a block RAM's word comes late in its clock).
    input  logic [4:0]           rd_x,
    input  logic [4:0]           rd_y,
    output logic [11:0]          rd_tag,
    output logic [15:0]          rd_depth,

    output logic [31:0]          quads,      // quads visited, since reset: for the counters

    output logic                 req_valid,  // reads only
    input  logic                 req_ready,
    output logic [AW-1:0]        req_addr,
    input  logic                 rsp_valid,
    input  logic [15:0]          rsp_rdata
);
    localparam int unsigned WORDS = 22;      // of a record: fields 0 to 10

    // ---- the four memories --------------------------------------------------------
    // A pixel's word: the depth of what is visible there (fog goes by it), the
    // depth later triangles are tested against (another one where a triangle
    // without depth write has won), the tag.
    logic [43:0] bank_q [4];
    logic        bank_re;
    logic [7:0]  bank_raddr;
    logic [3:0]  bank_we;
    logic [7:0]  bank_waddr;
    logic [43:0] bank_wdata [4];

    for (genvar k = 0; k < 4; k++) begin : g_bank
        ram_sync #(.WIDTH(44), .DEPTH(256)) u_ram (
            .clk, .wr_en(bank_we[k]), .wr_addr(bank_waddr), .wr_data(bank_wdata[k]),
            .rd_en(bank_re), .rd_addr(bank_raddr), .rd_data(bank_q[k])
        );
    end

    // ---- the list -----------------------------------------------------------------
    logic [11:0]          list [1 << LIST_BITS];
    logic [11:0]          list_q;
    logic [LIST_BITS-1:0] list_raddr;
    logic                 list_we;
    logic [LIST_BITS-1:0] list_waddr;

    always_ff @(posedge clk) begin
        if (list_we) list[list_waddr] <= rsp_rdata[11:0];
        list_q <= list[list_raddr];
    end

    // ---- fetching -----------------------------------------------------------------
    typedef enum logic [2:0] {F_IDLE, F_LIST, F_ENTRY, F_TAG, F_ADDR, F_RECORD, F_HOLD} fetch_t;
    fetch_t fstate;

    logic [LIST_BITS:0]    asked;            // reads sent
    logic [LIST_BITS:0]    got;              // answers there
    logic [LIST_BITS:0]    entry;            // the list entry being fetched
    logic [16*WORDS-1:0]   in_words;         // a record on its way in, first word lowest
    logic [16*WORDS-1:0]   next_words;       // the record that the walk takes next
    logic [11:0]           in_tag, next_tag; // their triangles' numbers
    logic                  next_valid;       // it is all there
    logic                  take;             // the walk takes it

    assign list_we    = (fstate == F_LIST) && rsp_valid;
    assign list_waddr = got[LIST_BITS-1:0];
    assign list_raddr = entry[LIST_BITS-1:0];

    always_ff @(posedge clk) begin
        if (take) next_valid <= 1'b0;

        unique case (fstate)
            F_IDLE: ;
            // The whole list, in one run.
            F_LIST: begin
                if (req_valid && req_ready) begin
                    asked    <= asked + (LIST_BITS + 1)'(1);
                    req_addr <= req_addr + AW'(1);
                    if (asked + (LIST_BITS + 1)'(1) == entries) req_valid <= 1'b0;
                end
                if (rsp_valid) got <= got + (LIST_BITS + 1)'(1);
                if (got == entries) begin
                    entry  <= '0;
                    fstate <= F_ENTRY;
                end
            end
            F_ENTRY: fstate <= (entry == entries) ? F_IDLE : F_TAG;   // the list memory is asked
            F_TAG: begin                  // out of the memory's register into one more
                in_tag <= list_q;
                fstate <= F_ADDR;
            end
            F_ADDR: begin
                req_valid <= 1'b1;
                req_addr  <= geom_base + AW'({in_tag, 5'd0});
                asked     <= '0;
                got       <= '0;
                fstate    <= F_RECORD;
            end
            F_RECORD: begin
                if (req_valid && req_ready) begin
                    asked    <= asked + (LIST_BITS + 1)'(1);
                    req_addr <= req_addr + AW'(1);
                    if (asked == (LIST_BITS + 1)'(WORDS - 1)) req_valid <= 1'b0;
                end
                if (rsp_valid) begin
                    in_words <= {rsp_rdata, in_words[16*WORDS-1:16]};
                    got        <= got + (LIST_BITS + 1)'(1);
                    if (got == (LIST_BITS + 1)'(WORDS - 1)) fstate <= F_HOLD;
                end
            end
            // Until the walk has taken the record before.
            F_HOLD: begin
                if (!next_valid) begin
                    next_words <= in_words;
                    next_tag   <= in_tag;
                    next_valid <= 1'b1;
                    entry      <= entry + (LIST_BITS + 1)'(1);
                    fstate     <= F_ENTRY;
                end
            end
            default: fstate <= F_IDLE;
        endcase

        if (start) begin
            req_valid  <= (entries != '0);
            req_addr   <= list_addr;
            asked      <= '0;
            got        <= '0;
            next_valid <= 1'b0;
            fstate     <= F_LIST;
        end

        if (rst) begin
            fstate     <= F_IDLE;
            req_valid  <= 1'b0;
            next_valid <= 1'b0;
        end
    end

    // ---- the walk -----------------------------------------------------------------
    typedef enum logic [2:0] {W_IDLE, W_CLEAR, W_READY, W_BOX, W_MUL, W_ADD, W_SUM, W_WALK} walk_t;
    walk_t wstate;

    /* verilator lint_off UNUSEDSIGNAL */
    logic [16*WORDS-1:0] rec;                // the record being walked
    /* verilator lint_on UNUSEDSIGNAL */
    logic [11:0]         tag;

    // Its fields (sim/ref_model/format.hpp).
    wire [9:0]         xmin = rec[9:0];
    wire [9:0]         xmax = rec[25:16];
    wire [9:0]         ymin = rec[32 +: 10];
    wire [9:0]         ymax = rec[48 +: 10];
    wire               no_write = rec[61];   // field 1, bits 29 and 30
    wire               no_test  = rec[62];
    wire signed [31:0] e0 [3];
    wire signed [15:0] ea [3];
    wire signed [15:0] eb [3];
    for (genvar i = 0; i < 3; i++) begin : g_edge
        assign e0[i] = rec[64 * (i + 1) +: 32];
        assign ea[i] = rec[64 * (i + 1) + 32 +: 16];
        assign eb[i] = rec[64 * (i + 1) + 48 +: 16];
    end
    wire [31:0] z0   = rec[32 * 8  +: 32];
    wire [31:0] dzdx = rec[32 * 9  +: 32];
    wire [31:0] dzdy = rec[32 * 10 +: 32];

    // The part of the box in this tile, in the tile's own pixels.
    wire [9:0] left   = {tx, 5'd0};
    wire [9:0] top    = {1'b0, ty, 5'd0};
    wire [4:0] x0_box = (xmin > left) ? {xmin[4:1], 1'b0} : 5'd0;
    wire [4:0] y0_box = (ymin > top)  ? {ymin[4:1], 1'b0} : 5'd0;
    wire [4:0] x1_box = (xmax[9:5] > tx)        ? 5'd31 : xmax[4:0];
    wire [4:0] y1_box = (ymax[9:5] > {1'b0, ty}) ? 5'd31 : ymax[4:0];
    wire       in_tile = xmin[9:5] <= tx && xmax[9:5] >= tx && ymin[9:5] <= {1'b0, ty} && ymax[9:5] >= {1'b0, ty}
                         && xmin <= xmax && ymin <= ymax;

    logic [4:0] x0, x1, y1;                  // the walk's first column, last pixel and last row
    logic [4:0] qx, qy;                      // the quad it is at (its upper left pixel)
    logic [9:0] first_x;                     // the first pixel on the screen
    logic [8:0] first_y;

    logic signed [25:0] pa [3], pb [3];      // A * x, B * y
    logic [31:0]        pzx, pzy;
    logic [25:0]        pzxl, pzyl;          // the depth's products in halves of 16 bits
    logic [15:0]        pzxh, pzyh;
    logic signed [31:0] e_first [3];         // the edge functions at the walk's first pixel
    logic signed [31:0] e_row [3], e_cur [3];  // the edge functions at the row's first quad, and at this one
    logic [31:0]        z_row, z_cur;
    logic signed [31:0] ex [3], ey [3], exy [3];   // a pixel to the right, down, and both
    logic [31:0]        zxy;

    // A quad's four pixels: k[0] is "the right one", k[1] "the lower one".
    logic [3:0]  inside_c;
    logic [15:0] depth_c [4];
    always_comb begin
        for (int k = 0; k < 4; k++) begin
            logic signed [31:0] step [3];
            /* verilator lint_off UNUSEDSIGNAL */
            logic [31:0]        zk;
            /* verilator lint_on UNUSEDSIGNAL */
            inside_c[k] = 1'b1;
            for (int i = 0; i < 3; i++) begin
                step[i] = (k == 0) ? 32'sd0 : (k == 1) ? ex[i] : (k == 2) ? ey[i] : exy[i];
                step[i] = e_cur[i] + step[i];
                if (step[i][31]) inside_c[k] = 1'b0;
            end
            zk = z_cur + ((k == 0) ? 32'd0 : (k == 1) ? dzdx : (k == 2) ? dzdy : zxy);
            depth_c[k] = zk[31:16];
        end
    end

    // One clock later the memories' words are there (a), another one later
    // they are compared and written (b).
    logic        b_valid;
    logic [3:0]  b_inside;
    logic [15:0] b_depth [4];
    logic [7:0]  b_addr;
    logic [11:0] b_tag;
    logic [43:0] bank_r [4];     // the memories' words, in registers
    logic        a_no_test, a_no_write, b_no_test, b_no_write;
    logic        a_valid;
    logic [3:0]  a_inside;
    logic [15:0] a_depth [4];
    logic [7:0]  a_addr;
    logic [11:0] a_tag;

    logic [7:0]  clear_at;
    // The quad is its row's last, the row the box's last: in registers, worked
    // out a clock ahead (they turn some 300 registers' enables). qx and qy
    // are even.
    logic        row_end, last_row, first_end;
    wire         last = row_end && last_row;

    assign take = (wstate == W_READY) && next_valid;

    always_comb begin
        bank_we    = '0;
        bank_waddr = b_addr;
        for (int k = 0; k < 4; k++) begin
            bank_wdata[k] = {b_depth[k], b_no_write ? bank_r[k][27:12] : b_depth[k], b_tag};
            if (b_valid && b_inside[k] && (b_no_test || b_depth[k] < bank_r[k][27:12])) bank_we[k] = 1'b1;
        end
        if (wstate == W_CLEAR) begin
            bank_we    = '1;
            bank_waddr = clear_at;
            for (int k = 0; k < 4; k++) bank_wdata[k] = {16'hFFFF, 16'hFFFF, 12'hFFF};
        end
        // Read: the walk's quad, or Pass 2B's pixel.
        if (busy) begin
            bank_re    = 1'b1;
            bank_raddr = {qy[4:1], qx[4:1]};
        end else begin
            bank_re    = 1'b1;
            bank_raddr = {rd_y[4:1], rd_x[4:1]};
        end
    end

    logic [1:0] rd_which, rd_which_r;
    always_ff @(posedge clk) begin
        rd_which   <= {rd_y[0], rd_x[0]};
        rd_which_r <= rd_which;
        bank_r     <= bank_q;
    end
    assign rd_depth = bank_r[rd_which_r][43:28];
    assign rd_tag   = bank_r[rd_which_r][11:0];

    logic walked_all;      // nothing left to fetch or walk
    assign walked_all = (fstate == F_IDLE) && !next_valid;
    assign busy = (wstate != W_IDLE) || (fstate != F_IDLE) || a_valid || b_valid;

    always_ff @(posedge clk) begin
        a_valid  <= 1'b0;
        b_valid  <= a_valid;
        b_inside <= a_inside;
        b_depth  <= a_depth;
        b_addr  <= a_addr;
        b_tag    <= a_tag;
        b_no_test  <= a_no_test;
        b_no_write <= a_no_write;

        unique case (wstate)
            W_IDLE: ;
            W_CLEAR: begin
                clear_at <= clear_at + 8'd1;
                if (clear_at == 8'd255) wstate <= W_READY;
            end
            W_READY: begin
                if (next_valid) begin
                    rec    <= next_words;
                    tag    <= next_tag;
                    wstate <= W_BOX;
                end else if (walked_all) begin
                    wstate <= W_IDLE;
                end
            end
            W_BOX: begin
                x0      <= x0_box;
                qx      <= x0_box;
                qy      <= y0_box;
                x1      <= x1_box;
                y1      <= y1_box;
                first_x <= {tx, x0_box};
                first_y <= {ty, y0_box};
                for (int i = 0; i < 3; i++) begin
                    ex[i]  <= 32'(ea[i]) <<< 4;
                    ey[i]  <= 32'(eb[i]) <<< 4;
                    exy[i] <= (32'(ea[i]) + 32'(eb[i])) <<< 4;
                end
                zxy    <= dzdx + dzdy;
                wstate <= in_tile ? W_MUL : W_READY;
            end
            W_MUL: begin
                for (int i = 0; i < 3; i++) begin
                    pa[i] <= ea[i] * $signed({1'b0, first_x});
                    pb[i] <= eb[i] * $signed({1'b0, first_y});
                end
                pzxl   <= dzdx[15:0] * 26'(first_x);
                pzxh   <= 16'(dzdx[31:16] * 26'(first_x));
                pzyl   <= dzdy[15:0] * 26'(first_y);
                pzyh   <= 16'(dzdy[31:16] * 26'(first_y));
                wstate <= W_ADD;
            end
            W_ADD: begin
                for (int i = 0; i < 3; i++) e_first[i] <= (32'(pa[i]) + 32'(pb[i])) <<< 4;
                pzx    <= 32'(pzxl) + {pzxh, 16'd0};
                pzy    <= 32'(pzyl) + {pzyh, 16'd0};
                wstate <= W_SUM;
            end
            W_SUM: begin
                for (int i = 0; i < 3; i++) begin
                    e_row[i] <= e0[i] + e_first[i];
                    e_cur[i] <= e0[i] + e_first[i];
                end
                z_row  <= z0 + pzx + pzy;
                z_cur  <= z0 + pzx + pzy;
                row_end   <= (6'(qx) + 6'd2 > 6'(x1));
                first_end <= (6'(qx) + 6'd2 > 6'(x1));
                last_row  <= (6'(qy) + 6'd2 > 6'(y1));
                wstate <= W_WALK;
            end
            W_WALK: begin
                a_valid  <= 1'b1;
                a_inside <= inside_c;
                a_depth  <= depth_c;
                a_addr  <= {qy[4:1], qx[4:1]};
                a_tag    <= tag;
                a_no_test  <= no_test;
                a_no_write <= no_write;
                quads    <= quads + 32'd1;
                if (!row_end) begin
                    row_end <= (6'(qx) + 6'd4 > 6'(x1));
                    qx <= qx + 5'd2;
                    for (int i = 0; i < 3; i++) e_cur[i] <= e_cur[i] + (ex[i] <<< 1);
                    z_cur <= z_cur + (dzdx << 1);
                end else begin
                    row_end  <= first_end;
                    last_row <= (6'(qy) + 6'd4 > 6'(y1));
                    qx <= x0;
                    qy <= qy + 5'd2;
                    for (int i = 0; i < 3; i++) begin
                        e_row[i] <= e_row[i] + (ey[i] <<< 1);
                        e_cur[i] <= e_row[i] + (ey[i] <<< 1);
                    end
                    z_row <= z_row + (dzdy << 1);
                    z_cur <= z_row + (dzdy << 1);
                end
                if (last) wstate <= W_READY;
            end
            default: wstate <= W_IDLE;
        endcase

        if (start) begin
            clear_at <= 8'd0;
            wstate   <= W_CLEAR;
        end

        if (rst) begin
            wstate  <= W_IDLE;
            a_valid <= 1'b0;
            b_valid <= 1'b0;
            quads   <= 32'd0;
        end
    end
endmodule
