// Pass 2A, hidden surface removal for one tile: which triangle is visible at each
// of its 1,024 pixels.
//
// What it does is sim/ref_model/pipeline.cpp, Hsr, on the triangles that
// sim/ref_model/indexed.cpp's board_records gives a tile. The tile's depths
// and tags (a triangle's number; 0xFFF: none) are kept in four memories of
// 256 entries, one for each of the four pixels of a 2 x 2 quad: a quad's
// pixels are then read, compared and written in one clock. What Pass 2B
// needs, a pixel's tag and the depth of what is visible, is there in two
// sets: this pass fills one (`set`) while Pass 2B reads the tile before out of
// the other. Both are in the same memories, the set above the quad's number, as
// one is only written and the other only read. The depths that triangles are
// tested against are this pass's own.
//
//   1. The depths are set to the farthest and the tags to "none" (256
//      clocks).
//   2. The tile's list is a stretch of the entries in block RAM
//      (rtl/tile/tile_load.sv), from `first` up to `stop`. For each entry the
//      triangle is set up from its vertices (rtl/tile/tile_setup.sv): three
//      edge functions, the depth plane, the bounding box. The next triangle
//      is set up while the one before is walked. An entry that names no
//      triangle of the frame, or whose triangle is not drawn (no area,
//      culled) is passed over. The first translucent entry ends the pass, and
//      `more` says that there is one.
//   3. The walk: the part of the bounding box in this tile, by blocks of
//      8 x 8 pixels. A block is left out if the triangle has no pixel in it
//      (an edge function negative at all its corners) or cannot win one
//      (its nearest depth there is not nearer than the block's word, a
//      depth none of the block's pixels is beyond). The blocks are looked
//      at a clock each, ahead of the quads. In a block: a quad a clock.
//      An edge function's value at a pixel is its value at pixel (0, 0) plus
//      16 A x + 16 B y; four clocks take it to the walk's first
//      pixel (multiplications by a pixel number), after that only additions.
//      A pixel is inside if all three are not negative. Its depth is stepped
//      the same way. Nearer than what the memory has: depth and tag are
//      written. (Of two at the same depth the first stays.) That is the
//      depth function LESS; a material can ask for another one (`func`).
//
// A quad's read and its write are two clocks apart (the memories' words come
// late in their clock and go into registers first), a triangle visits each
// quad once, and the next triangle's set-up takes longer than that: so no
// read meets a write on its way.
//
// Pass 2B reads the other set through `rd_*`, at any time.
//
// The translucent triangles of the tile come in a second pass (`start_over`,
// when the first is done and `more` is high; tx, ty, first, stop still hold).
// It goes on in the list where the first stopped, against the depths the
// first has left, and walks the same way; but the pixels a triangle wins are
// not written into a set, which has gone to Pass 2B with the tile. They go out
// as quads (`qd_*`, to rtl/tile/tile_quads.sv), one after the other, and the
// walk stands still while `qd_room` is low. An opaque entry behind a
// translucent one is passed over and counted.
//
// A translucent triangle with an alpha test (a cut-out: field 1, bit 27) has
// pixels that may turn out not to be there. That shows only at the end
// (rtl/tile/tile_blend.sv, docs/design.md, "Cut-outs"). So here it changes no depth
// and no block's word; and from then on a triangle that wins only at equal
// depth sends its nearer pixels too, which may be meant for the cut-out's.
// `qd_won` tells those that have won by the depths here from those.
module tile_hsr #(
    parameter int unsigned LIST_AW = 14      // the lists have 2**LIST_AW entries in all
) (
    input  logic                 clk,
    input  logic                 rst,        // synchronous, active high

    input  logic                 start,      // one clock, not while busy
    input  logic                 start_over, // the same, for the tile's translucent triangles
    output logic                 busy,
    output logic                 more,       // when done: there are some
    input  logic [4:0]           tx,         // the tile; these hold while busy
    input  logic [3:0]           ty,
    input  logic                 set,        // the set of memories it goes into (not in the second pass)
    input  logic [LIST_AW:0]     first,      // its list: from this entry
    input  logic [LIST_AW:0]     stop,       // up to this one, which is not its own
    input  logic [12:0]          triangles,  // how many the frame has

    // For Pass 2B, out of the other set: a pixel's tag and depth, two clocks
    // after its position: one for the memories, one for the registers their
    // words go into (a block RAM's word comes late in its clock).
    input  logic [4:0]           rd_x,
    input  logic [4:0]           rd_y,
    output logic [11:0]          rd_tag,
    output logic [15:0]          rd_depth,

    // The second pass's pixels.
    output logic                 qd_valid,
    output logic [3:0]           qd_mask,
    output logic [3:0]           qd_won,     // of those: they win against the depths here
    output logic                 qd_always,  // the triangle's depth function is ALWAYS
    output logic                 qd_farther, // and it writes depth: it may put a farther one there
    output logic [7:0]           qd_addr,
    output logic [11:0]          qd_tag,
    output logic [3:0][15:0]     qd_depth,
    input  logic                 qd_room,    // for those already on their way

    output logic [31:0]          quads,      // quads visited, since reset: for the counters
    output logic [15:0]          passed,     // entries passed over: no triangle, or out of order; since reset

    // The frame's memories.
    output logic [LIST_AW-1:0]   list_raddr,
    input  logic [12:0]          list_q,
    output logic [11:0]          tri_raddr,
    input  logic [43:0]          tri_q,
    output logic [11:0]          pos_raddr,
    input  logic [43:0]          pos_q,
    output logic [7:0]           mat_raddr,
    input  logic [21:0]          mat_q
);
    // ---- the four memories --------------------------------------------------------
    // A pixel's word in a set: the depth of what is visible there (fog goes by
    // it), the tag. Beside them the depth later triangles are tested against
    // (another one where a triangle without depth write has won).
    logic [27:0] bank_q [4];
    logic [3:0]  bank_we;
    logic [7:0]  bank_waddr;
    logic [27:0] bank_wdata [4];
    logic [15:0] test_q [4], test_wdata [4];
    logic [3:0]  test_we;
    logic [7:0]  walk_addr;

    for (genvar k = 0; k < 4; k++) begin : g_bank
        ram_sync #(.WIDTH(28), .DEPTH(512)) u_ram (
            .clk, .wr_en(bank_we[k]), .wr_addr({set, bank_waddr}), .wr_data(bank_wdata[k]),
            .rd_en(1'b1), .rd_addr({!set, rd_y[4:1], rd_x[4:1]}), .rd_data(bank_q[k])
        );
    end

    for (genvar k = 0; k < 4; k++) begin : g_test
        ram_sync #(.WIDTH(16), .DEPTH(256)) u_ram (
            .clk, .wr_en(test_we[k]), .wr_addr(bank_waddr), .wr_data(test_wdata[k]),
            .rd_en(1'b1), .rd_addr(walk_addr), .rd_data(test_q[k])
        );
    end

    logic over;                              // the second pass

    // ---- the triangles, one after the other -----------------------------------------
    localparam int unsigned WORDS = 22;      // of a record: fields 0 to 10

    typedef enum logic [2:0] {F_IDLE, F_ENTRY, F_WAIT, F_TAG, F_ADDR, F_RECORD, F_HOLD} fetch_t;
    fetch_t fstate;

    logic [LIST_AW:0]      entry;            // the list entry being worked on
    logic [16*WORDS-1:0]   in_words;         // a record that is set up, first word lowest
    logic [16*WORDS-1:0]   next_words;       // the record that the walk takes next
    logic [11:0]           in_tag, next_tag; // their triangles' numbers
    logic                  in_translucent;
    logic                  next_valid;       // it is all there
    logic                  take;             // the walk takes it

    logic                  su_start, su_done, su_drawn;
    logic [16*WORDS-1:0]   su_record;

    assign list_raddr = entry[LIST_AW-1:0];

    /* verilator lint_off PINCONNECTEMPTY */
    tile_setup u_setup (
        .clk, .rst,
        .start   (su_start),
        .triangle(in_tag),
        .busy    (),
        .done    (su_done),
        .drawn   (su_drawn),
        .record  (su_record),
        .tri_raddr, .tri_q, .pos_raddr, .pos_q, .mat_raddr, .mat_q
    );
    /* verilator lint_on PINCONNECTEMPTY */

    always_ff @(posedge clk) begin
        su_start <= 1'b0;
        if (take) next_valid <= 1'b0;

        unique case (fstate)
            F_IDLE: ;
            F_ENTRY: fstate <= (entry == stop) ? F_IDLE : F_WAIT;  // the list memory is asked
            F_WAIT: fstate <= F_TAG;      // its word is on the way
            F_TAG: begin
                in_tag         <= list_q[11:0];
                in_translucent <= list_q[12];
                fstate         <= F_ADDR;
            end
            F_ADDR: begin
                if (in_translucent && !over) begin           // the first pass's end
                    more   <= 1'b1;
                    fstate <= F_IDLE;
                end else if (in_translucent != over || {1'b0, in_tag} >= triangles) begin
                    passed <= passed + 16'd1;
                    entry  <= entry + (LIST_AW + 1)'(1);
                    fstate <= F_ENTRY;
                end else begin
                    su_start <= 1'b1;
                    fstate   <= F_RECORD;
                end
            end
            F_RECORD: begin
                if (su_done) begin
                    in_words <= su_record;
                    if (su_drawn) begin
                        fstate <= F_HOLD;
                    end else begin
                        entry  <= entry + (LIST_AW + 1)'(1);
                        fstate <= F_ENTRY;
                    end
                end
            end
            // Until the walk has taken the record before.
            F_HOLD: begin
                if (!next_valid) begin
                    next_words <= in_words;
                    next_tag   <= in_tag;
                    next_valid <= 1'b1;
                    entry      <= entry + (LIST_AW + 1)'(1);
                    fstate     <= F_ENTRY;
                end
            end
            default: fstate <= F_IDLE;
        endcase

        if (start) begin
            entry      <= first;
            next_valid <= 1'b0;
            fstate     <= F_ENTRY;
            over       <= 1'b0;
            more       <= 1'b0;
        end
        if (start_over) begin                // from the entry where the first pass stopped
            fstate     <= F_ENTRY;
            over       <= 1'b1;
        end

        if (rst) begin
            fstate     <= F_IDLE;
            next_valid <= 1'b0;
            su_start   <= 1'b0;
            passed     <= 16'd0;
            over       <= 1'b0;
            more       <= 1'b0;
        end
    end

    // ---- the walk -----------------------------------------------------------------
    typedef enum logic [2:0] {W_IDLE, W_CLEAR, W_READY, W_BOX, W_MUL, W_ADD, W_SUM, W_SCAN} walk_t;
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
    logic              no_write;             // it changes no depth: field 1, bit 29, or it is a cut-out
    logic              nearer_too;           // EQUAL after a cut-out
    logic              cut_outs;             // the tile has had one
    // The depth function, field 1, bits 28 and 30. A pixel wins if it is nearer than what is there
    // (LESS), always, if it is nearer or as near (LEQUAL), or only if it is as near (EQUAL).
    localparam logic [1:0] ALWAYS = 2'd1, EQUAL = 2'd3;      // LESS 0, LEQUAL 2
    wire [1:0]         func     = {rec[60], rec[62]};
    wire               no_test  = (func == ALWAYS);
    wire               tie_wins = func[1];                   // as near is enough: LEQUAL, EQUAL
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

    // ---- by blocks ------------------------------------------------------------------
    // The tile is 4 x 4 blocks of 8 x 8 pixels. The blocks the box touches are
    // looked at one after the other (a block a clock), ahead of the quads:
    //
    //   P0  the block's number; the edge functions and the depth at its
    //       first pixel
    //   P1  each edge function at the corner pixel where it is largest
    //       (negative there: no pixel of the triangle in the block) and
    //       where it is smallest (not negative there: all 64 inside); the
    //       depth at the corner pixel where it is nearest
    //   P2  the depth at the farthest corner, and whether the 32 bits have
    //       wrapped on the way (then the corners say nothing); nearest not
    //       nearer than the block's word (nor as near, where that wins): the
    //       triangle cannot win a pixel there. A block that is not left out waits here for the walk
    //   P3  the block's word, if the triangle changes it (with EQUAL it
    //       does not: it changes no depth, and where it loses a farther one stays)
    //
    // A block's word is a depth that none of its 64 pixels' is beyond
    // (sim/ref_model/pipeline.cpp, Hsr::triangle, is the definition).
    logic [1:0] bx_lo, bx_hi, by_lo, by_hi;  // the blocks the box touches
    logic [2:0] x_in, x_out, y_in, y_out;    // the box's first and last pixel within its first and last block
    logic [9:0] first_x;                     // the first block's first pixel on the screen
    logic [8:0] first_y;

    logic signed [25:0] pa [3], pb [3];      // A * x, B * y
    logic [31:0]        pzx, pzy;
    logic [25:0]        pzxl, pzyl;          // the depth's products in halves of 16 bits
    logic [15:0]        pzxh, pzyh;
    logic signed [31:0] e_first [3];         // the edge functions at the first block's first pixel
    logic signed [31:0] ex [3], ey [3], exy [3];   // a pixel to the right, down, and both
    logic [31:0]        zxy;

    // Once a triangle: seven pixels' worth of each step, and from them the
    // way to the corners; the way from a block's first pixel to the box's.
    logic signed [31:0] e7x [3], e7y [3];
    logic signed [34:0] z7x, z7y;
    logic signed [31:0] e_most [3], e_least [3];
    logic [31:0]        z_least;
    logic [35:0]        z_span;
    logic signed [31:0] e_in_x [3], e_in_y [3];
    logic [31:0]        z_in_x, z_in_y;
    wire  signed [31:0] zx = $signed(dzdx), zy = $signed(dzdy);

    logic [15:0] word [16];                  // the blocks' words

    // P0
    logic               p0_valid;
    logic [1:0]         p0_bx, p0_by;
    logic signed [31:0] p0_e [3], p0_e_row [3];
    logic [31:0]        p0_z, p0_z_row;
    // P1
    logic               p1_valid, p1_outside, p1_covered;
    logic [1:0]         p1_bx, p1_by;
    logic signed [31:0] p1_e [3];
    logic [31:0]        p1_z, p1_near;
    // P2
    logic               p2_valid;            // a block the walk has to take
    logic [1:0]         p2_bx, p2_by;
    logic signed [31:0] p2_e [3];
    logic [31:0]        p2_z;
    logic [2:0]         p2_x0, p2_x1, p2_y0, p2_y1;
    // P3
    logic               p3_valid, p3_covered, p3_sound;
    logic [3:0]         p3_at;
    logic [15:0]        p3_far, p3_word;

    logic [2:0] most_negative, least_negative;
    always_comb begin
        for (int i = 0; i < 3; i++) begin
            /* verilator lint_off UNUSEDSIGNAL */
            logic signed [31:0] most, least;
            /* verilator lint_on UNUSEDSIGNAL */
            most  = p0_e[i] + e_most[i];
            least = p0_e[i] + e_least[i];
            most_negative[i]  = most[31];
            least_negative[i] = least[31];
        end
    end

    /* verilator lint_off UNUSEDSIGNAL */
    wire [35:0] far_c    = {4'd0, p1_near} + z_span;
    /* verilator lint_on UNUSEDSIGNAL */
    wire        sound_c  = far_c[35:32] == 4'd0;
    wire        hidden_c = !no_test && sound_c && {p1_near[31:16], 1'b0} >= {word[{p1_by, p1_bx}], tie_wins};   // as near: hidden, or not

    // ---- the quads of a block -----------------------------------------------------------
    logic        walking;
    logic [1:0]  w_bx, w_by;
    logic [2:0]  x0, x1, y1;                 // within the block: the walk's first column, last pixel and last row
    logic [2:0]  qx, qy;                     // the quad it is at (its upper left pixel)
    logic signed [31:0] e_row [3], e_cur [3];  // the edge functions at the row's first quad, and at this one
    logic [31:0]        z_row, z_cur;
    assign walk_addr = {w_by, qy[2:1], w_bx, qx[2:1]};
    logic        hold;                       // no room for the second pass's quads: the walk stands still
    always_ff @(posedge clk) hold <= over && !qd_room;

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
    // What the comparison of a pixel's depth decides, worked out the clock before, as the comparison is what is late: whether the
    // pixel is to be written among the depths tested against, among the tile's depths and tags, or sent on (the second pass),
    logic [3:0]  b_test, b_bank, b_send;
    // and what makes it win: anything, a nearer depth, the same depth; and what makes it be sent all the same.
    logic        b_always, b_less, b_same, b_less_sent;
    logic [15:0] b_depth [4];
    logic [7:0]  b_addr;
    logic [11:0] b_tag;
    logic [27:0] bank_r [4];     // the memories' words, in registers
    logic [15:0] test_r [4];
    logic        a_no_write, b_no_write, a_nearer_too;
    logic [1:0]  a_func;
    logic        a_valid;
    logic [3:0]  a_inside;
    logic [15:0] a_depth [4];
    logic [7:0]  a_addr;
    logic [11:0] a_tag;

    logic [7:0]  clear_at;
    // The quad is its row's last, the row the block's last: in registers,
    // worked out a clock ahead. qx and qy are even.
    logic        row_end, last_row, first_end;
    wire         last = row_end && last_row;

    assign take = (wstate == W_READY) && next_valid;

    // The walk takes the block waiting in P2 when it is free, or at its last
    // quad; then the blocks behind move up.
    wire w_free  = !walking || (last && !hold);
    wire advance = !p2_valid || w_free;

    logic [3:0] nearer, same, wins, sent;
    always_comb begin
        bank_waddr = b_addr;
        for (int k = 0; k < 4; k++) begin
            nearer[k]     = b_depth[k] < test_r[k];
            same[k]       = b_depth[k] == test_r[k];
            wins[k]       = b_always || (b_less && nearer[k]) || (b_same && same[k]);
            sent[k]       = b_send[k] && (b_always || (b_less_sent && nearer[k]) || (b_same && same[k]));
            bank_wdata[k] = {b_depth[k], b_tag};
            test_wdata[k] = b_depth[k];
            test_we[k]    = b_test[k] && wins[k];
            bank_we[k]    = b_bank[k] && wins[k];
        end
        if (wstate == W_CLEAR) begin
            bank_we    = 4'b1111;
            test_we    = 4'b1111;
            bank_waddr = clear_at;
            for (int k = 0; k < 4; k++) begin
                bank_wdata[k] = {16'hFFFF, 12'hFFF};
                test_wdata[k] = 16'hFFFF;
            end
        end
    end

    logic [1:0] rd_which, rd_which_r;
    always_ff @(posedge clk) begin
        rd_which   <= {rd_y[0], rd_x[0]};
        rd_which_r <= rd_which;
        bank_r     <= bank_q;
        test_r     <= test_q;
        // The second pass's pixels.
        qd_valid   <= |sent && !rst;
        qd_mask    <= sent;
        qd_won     <= b_send & wins;
        qd_always  <= b_always;
        qd_farther <= b_always && !b_no_write;
        qd_addr    <= b_addr;
        qd_tag     <= b_tag;
        for (int k = 0; k < 4; k++) qd_depth[k] <= b_depth[k];
    end
    assign rd_depth = bank_r[rd_which_r][27:12];
    assign rd_tag   = bank_r[rd_which_r][11:0];

    logic walked_all;      // nothing left to fetch or walk
    assign walked_all = (fstate == F_IDLE) && !next_valid;
    assign busy = (wstate != W_IDLE) || (fstate != F_IDLE) || a_valid || b_valid || qd_valid;

    always_ff @(posedge clk) begin
        a_valid  <= 1'b0;
        b_valid  <= a_valid;
        b_depth  <= a_depth;
        b_addr  <= a_addr;
        b_tag    <= a_tag;
        b_no_write <= a_no_write;
        // (`over` changes only while no quad is on its way.)
        b_test      <= a_inside & {4{a_valid && !a_no_write && !rst}};
        b_bank      <= a_inside & {4{a_valid && !over && !rst}};
        b_send      <= a_inside & {4{a_valid && over && !rst}};
        b_always    <= (a_func == ALWAYS);
        b_less      <= (a_func != EQUAL);
        b_same      <= a_func[1];
        b_less_sent <= (a_func != EQUAL) || a_nearer_too;
        p3_valid <= 1'b0;

        // P3: the block's word.
        // (`p3_word` is the word as P2 read it: nothing else writes that block's
        // word in between.)
        if (p3_valid) begin
            if (no_test) word[p3_at] <= !p3_sound ? 16'hFFFF : (p3_covered || p3_far > p3_word) ? p3_far : p3_word;
            else if (p3_covered && p3_sound && p3_far < p3_word) word[p3_at] <= p3_far;
        end

        unique case (wstate)
            W_IDLE: ;
            W_CLEAR: begin
                clear_at <= clear_at + 8'd1;
                for (int i = 0; i < 16; i++) word[i] <= 16'hFFFF;
                if (clear_at == 8'd255) wstate <= W_READY;
            end
            W_READY: begin
                if (next_valid) begin
                    rec    <= next_words;
                    tag    <= next_tag;
                    // (Field 1's bits.)
                    no_write   <= next_words[61] || (over && next_words[59]);
                    nearer_too <= over && cut_outs && {next_words[60], next_words[62]} == EQUAL;
                    if (over && next_words[59]) cut_outs <= 1'b1;
                    wstate <= W_BOX;
                end else if (walked_all) begin
                    wstate <= W_IDLE;
                end
            end
            W_BOX: begin
                bx_lo   <= x0_box[4:3];
                bx_hi   <= x1_box[4:3];
                by_lo   <= y0_box[4:3];
                by_hi   <= y1_box[4:3];
                x_in    <= x0_box[2:0];
                x_out   <= x1_box[2:0];
                y_in    <= y0_box[2:0];
                y_out   <= y1_box[2:0];
                first_x <= {tx, x0_box[4:3], 3'd0};
                first_y <= {ty, y0_box[4:3], 3'd0};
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
                    e7x[i] <= (ex[i] <<< 3) - ex[i];
                    e7y[i] <= (ey[i] <<< 3) - ey[i];
                    e_in_x[i] <= (x_in[2] ? ex[i] <<< 2 : 32'sd0) + (x_in[1] ? ex[i] <<< 1 : 32'sd0);
                    e_in_y[i] <= (y_in[2] ? ey[i] <<< 2 : 32'sd0) + (y_in[1] ? ey[i] <<< 1 : 32'sd0);
                end
                z7x    <= (35'(zx) <<< 3) - 35'(zx);
                z7y    <= (35'(zy) <<< 3) - 35'(zy);
                z_in_x <= (x_in[2] ? dzdx << 2 : 32'd0) + (x_in[1] ? dzdx << 1 : 32'd0);
                z_in_y <= (y_in[2] ? dzdy << 2 : 32'd0) + (y_in[1] ? dzdy << 1 : 32'd0);
                pzxl   <= dzdx[15:0] * 26'(first_x);
                pzxh   <= 16'(dzdx[31:16] * 26'(first_x));
                pzyl   <= dzdy[15:0] * 26'(first_y);
                pzyh   <= 16'(dzdy[31:16] * 26'(first_y));
                wstate <= W_ADD;
            end
            W_ADD: begin
                for (int i = 0; i < 3; i++) begin
                    e_first[i] <= (32'(pa[i]) + 32'(pb[i])) <<< 4;
                    e_most[i]  <= (ex[i] > 32'sd0 ? e7x[i] : 32'sd0) + (ey[i] > 32'sd0 ? e7y[i] : 32'sd0);
                    e_least[i] <= (ex[i][31] ? e7x[i] : 32'sd0) + (ey[i][31] ? e7y[i] : 32'sd0);
                end
                z_least <= (zx[31] ? z7x[31:0] : 32'd0) + (zy[31] ? z7y[31:0] : 32'd0);
                z_span  <= 36'(zx[31] ? -z7x : z7x) + 36'(zy[31] ? -z7y : z7y);
                pzx    <= 32'(pzxl) + {pzxh, 16'd0};
                pzy    <= 32'(pzyl) + {pzyh, 16'd0};
                wstate <= W_SUM;
            end
            W_SUM: begin
                for (int i = 0; i < 3; i++) begin
                    p0_e[i]     <= e0[i] + e_first[i];
                    p0_e_row[i] <= e0[i] + e_first[i];
                end
                p0_z     <= z0 + pzx + pzy;
                p0_z_row <= z0 + pzx + pzy;
                p0_bx    <= bx_lo;
                p0_by    <= by_lo;
                p0_valid <= 1'b1;
                wstate   <= W_SCAN;
            end
            W_SCAN: begin
                if (advance) begin
                    // P0: on to the next block.
                    if (p0_bx != bx_hi) begin
                        p0_bx <= p0_bx + 2'd1;
                        for (int i = 0; i < 3; i++) p0_e[i] <= p0_e[i] + (ex[i] <<< 3);
                        p0_z <= p0_z + (dzdx << 3);
                    end else begin
                        p0_bx <= bx_lo;
                        p0_by <= p0_by + 2'd1;
                        for (int i = 0; i < 3; i++) begin
                            p0_e_row[i] <= p0_e_row[i] + (ey[i] <<< 3);
                            p0_e[i]     <= p0_e_row[i] + (ey[i] <<< 3);
                        end
                        p0_z_row <= p0_z_row + (dzdy << 3);
                        p0_z     <= p0_z_row + (dzdy << 3);
                        if (p0_by == by_hi) p0_valid <= 1'b0;
                    end
                    // P1
                    p1_valid   <= p0_valid;
                    p1_bx      <= p0_bx;
                    p1_by      <= p0_by;
                    p1_e       <= p0_e;
                    p1_z       <= p0_z;
                    p1_near    <= p0_z + z_least;
                    p1_outside <= |most_negative;
                    p1_covered <= ~|least_negative;
                    // P2
                    p2_valid <= p1_valid && !p1_outside && !hidden_c;
                    p2_bx    <= p1_bx;
                    p2_by    <= p1_by;
                    for (int i = 0; i < 3; i++)
                        p2_e[i] <= p1_e[i] + (p1_bx == bx_lo ? e_in_x[i] : 32'sd0) + (p1_by == by_lo ? e_in_y[i] : 32'sd0);
                    p2_z  <= p1_z + (p1_bx == bx_lo ? z_in_x : 32'd0) + (p1_by == by_lo ? z_in_y : 32'd0);
                    p2_x0 <= (p1_bx == bx_lo) ? x_in : 3'd0;
                    p2_x1 <= (p1_bx == bx_hi) ? x_out : 3'd7;
                    p2_y0 <= (p1_by == by_lo) ? y_in : 3'd0;
                    p2_y1 <= (p1_by == by_hi) ? y_out : 3'd7;
                    // P3
                    p3_valid   <= p1_valid && !p1_outside && !hidden_c && !no_write && func != EQUAL;
                    p3_at      <= {p1_by, p1_bx};
                    p3_far     <= far_c[31:16];
                    p3_word    <= word[{p1_by, p1_bx}];
                    p3_covered <= p1_covered;
                    p3_sound   <= sound_c;
                end

                // The quads.
                if (walking && !hold) begin
                    a_valid  <= 1'b1;
                    a_inside <= inside_c;
                    a_depth  <= depth_c;
                    a_addr   <= walk_addr;
                    a_tag    <= tag;
                    a_func     <= func;
                    a_no_write <= no_write;
                    a_nearer_too <= nearer_too;
                    quads    <= quads + 32'd1;
                    if (!row_end) begin
                        row_end <= (4'(qx) + 4'd4 > 4'(x1));
                        qx <= qx + 3'd2;
                        for (int i = 0; i < 3; i++) e_cur[i] <= e_cur[i] + (ex[i] <<< 1);
                        z_cur <= z_cur + (dzdx << 1);
                    end else begin
                        row_end  <= first_end;
                        last_row <= (4'(qy) + 4'd4 > 4'(y1));
                        qx <= x0;
                        qy <= qy + 3'd2;
                        for (int i = 0; i < 3; i++) begin
                            e_row[i] <= e_row[i] + (ey[i] <<< 1);
                            e_cur[i] <= e_row[i] + (ey[i] <<< 1);
                        end
                        z_row <= z_row + (dzdy << 1);
                        z_cur <= z_row + (dzdy << 1);
                    end
                    if (last) walking <= 1'b0;
                end
                if (p2_valid && w_free) begin
                    walking   <= 1'b1;
                    w_bx      <= p2_bx;
                    w_by      <= p2_by;
                    x0        <= p2_x0;
                    x1        <= p2_x1;
                    y1        <= p2_y1;
                    qx        <= p2_x0;
                    qy        <= p2_y0;
                    e_row     <= p2_e;
                    e_cur     <= p2_e;
                    z_row     <= p2_z;
                    z_cur     <= p2_z;
                    row_end   <= (4'(p2_x0) + 4'd2 > 4'(p2_x1));
                    first_end <= (4'(p2_x0) + 4'd2 > 4'(p2_x1));
                    last_row  <= (4'(p2_y0) + 4'd2 > 4'(p2_y1));
                end

                if (!p0_valid && !p1_valid && !p2_valid && !walking) wstate <= W_READY;
            end
            default: wstate <= W_IDLE;
        endcase

        if (start) begin
            cut_outs <= 1'b0;
            clear_at <= 8'd0;
            wstate   <= W_CLEAR;
        end
        if (start_over) wstate <= W_READY;   // the depths and the blocks' words stay as they are

        if (rst) begin
            wstate   <= W_IDLE;
            a_valid  <= 1'b0;
            b_valid  <= 1'b0;
            p0_valid <= 1'b0;
            p1_valid <= 1'b0;
            p2_valid <= 1'b0;
            p3_valid <= 1'b0;
            walking  <= 1'b0;
            quads    <= 32'd0;
        end
    end
`ifndef SYNTHESIS
    // Two quads in two clocks are one triangle's: what goes along with a quad may come from the stage in front of it.
    always_ff @(posedge clk) begin
        if (!rst) assert (!(a_valid && b_valid && a_tag != b_tag)) else $error("tile_hsr: two triangles' quads without a clock between");
        if (!rst) assert (!(b_valid && |(over ? b_bank : b_send))) else $error("tile_hsr: the pass changed with a quad on its way");
    end
`endif
endmodule
