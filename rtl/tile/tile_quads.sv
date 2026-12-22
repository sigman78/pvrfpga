// The translucent pixels between Pass 2A and Pass 2B: quads in, pixels out.
//
// Pass 2A finds up to four pixels of a triangle in a clock (a quad of 2 x 2),
// Pass 2B takes one. The quads wait here, in block RAM, and are taken apart
// at the end: upper left, upper right, lower left, lower right, those that
// are there. The order is kept, and that is what makes the blending right:
// it is the order in which the triangles were given.
//
// Pass 2A stops its walk while `room` is low. It has a few quads on their way
// by then, so `room` goes low while there are still places for them.
//
// The look before shading (docs/alpha-test.md, step 4). Pass 2A does not know what a
// triangle with an alpha test hides. The blender does, once its pixels have come
// through: the depths it writes (`land`) are kept here a second time, in four
// memories, so that a quad's four can be read at once. A pixel that is behind the
// depth at its place cannot be drawn any more, as depths only come nearer; it is
// left out, and a quad with none left takes no more than its one clock. So:
//
//   - Nothing is left out until a translucent pixel of the tile has landed. Its opaque
//     pixels are then all through, and with them the depths of the tile before.
//   - A depth function ALWAYS that writes depth can move a depth away. From the
//     first quad of such a triangle on nothing of the tile is left out.
//   - A pixel at the same depth stays, whatever its function: one comparison for all.
//   - A depth that is written in the clock in which it is read is not used.
//
// Whether a pixel is drawn is still settled at the end, by the blender. What is missed here
// (pixels still in the pipeline) costs time and nothing else.
//
// Stages: 1 the quad in a register, its place at the memories; 2 their words are there;
// 3 in registers; 4 compared; 5 what is left of the quad, on to a short queue.
module tile_quads #(
    parameter int unsigned DEPTH = 512,         // quads; a power of two
    parameter int unsigned SHORT = 8            // the queue behind the look, and the most quads from there on; a power of two
) (
    input  logic             clk,
    input  logic             rst,               // synchronous, active high

    input  logic             in_valid,          // one quad; there must have been room
    input  logic [3:0]       in_mask,           // which of its pixels, at least one: [0] left, [1] right, [2], [3] below
    input  logic [3:0]       in_won,            // goes with each pixel
    input  logic             in_always,         // depth function ALWAYS
    input  logic             in_farther,        // and it writes depth
    input  logic [7:0]       in_addr,           // [3:0] column, [7:4] row, of the tile's 16 x 16 quads
    input  logic [11:0]      in_tag,            // the triangle
    input  logic [3:0][15:0] in_depth,
    output logic             room,

    input  logic             tile_start,        // one clock, before a tile's first quad; the blender is idle
    input  logic             land,              // the blender writes a depth: where, what, and on top whether a translucent pixel does
    input  logic [9:0]       land_id,
    input  logic [16:0]      land_depth,
    output logic [31:0]      skipped,           // pixels left out, since reset

    output logic             out_valid,
    input  logic             out_ready,
    output logic [9:0]       out_id,            // [4:0] column, [9:5] row
    output logic             out_won,
    output logic [11:0]      out_tag,
    output logic [15:0]      out_depth,
    output logic             empty              // no pixel here, nor in the quad that comes in
);
    localparam int unsigned CW    = $clog2(DEPTH + 1);
    localparam int unsigned SPARE = 12;         // up to 6 quads come after `room` has gone (measured: 506 held at most)

    typedef struct packed {
        logic [3:0]       mask;
        logic [3:0]       won;
        logic             no_test, farther;
        logic [7:0]       addr;
        logic [11:0]      tag;
        logic [3:0][15:0] depth;
    } quad_t;

    logic  head_valid, head_take;
    quad_t head;                                // the queue's oldest
    logic          took;                        // `head_take`, a clock ago
    logic [CW-1:0] held;                        // in the queue: at least, as one taken is counted a clock late

    /* verilator lint_off PINCONNECTEMPTY */
    fifo_sync #(.WIDTH($bits(quad_t)), .DEPTH(DEPTH)) u_fifo (
        .clk, .rst,
        .in_data  ({in_mask, in_won, in_always, in_farther, in_addr, in_tag, in_depth}),
        .in_valid (in_valid),
        .in_ready (),                           // always, by `room`
        .out_data (head),
        .out_valid(head_valid),
        .out_ready(head_take)
    );
    /* verilator lint_on PINCONNECTEMPTY */

    // ---- the look ---------------------------------------------------------------------
    logic        land_q, any_landed;            // the blender's write, a clock later; one of a translucent pixel has been
    logic [9:0]  land_id_q;
    logic [16:0] land_depth_q;
    logic [4:1]  v;
    quad_t       q [1:4];
    logic        open_2, open_3, open_4;        // what is read is this tile's
    logic [3:0]  clash_2;                       // it is being written
    logic [16:0] there_2 [4], there_3 [4];
    logic [3:0]  behind_4;
    logic        farther;                       // depths may have gone away from the eye
    logic [$clog2(SHORT+1)-1:0] coming;         // quads in the stages and in the short queue

    for (genvar b = 0; b < 4; b++) begin : g_bank
        ram_sync #(.WIDTH(17), .DEPTH(256), .BYPASS(1'b0)) u_landed (
            .clk,
            .wr_en(land_q && {land_id_q[5], land_id_q[0]} == 2'(b)), .wr_addr({land_id_q[9:6], land_id_q[4:1]}), .wr_data(land_depth_q),
            .rd_en(1'b1), .rd_addr(q[1].addr), .rd_data(there_2[b])
        );
    end

    wire [3:0] leave_out = (open_4 && !farther && !q[4].no_test) ? behind_4 & q[4].mask : 4'd0;
    wire [3:0] stay      = q[4].mask & ~leave_out;
    logic       v_5, gone;                      // to the short queue; or nothing is left of it
    quad_t      q_5;
    logic [2:0] count_5;

    logic  next_valid, next_take;
    quad_t next;                                // the short queue's oldest
    /* verilator lint_off UNUSEDSIGNAL */
    quad_t now;                                 // the quad being taken apart
    /* verilator lint_on UNUSEDSIGNAL */
    /* verilator lint_off PINCONNECTEMPTY */
    fifo_sync #(.WIDTH($bits(quad_t)), .DEPTH(SHORT)) u_short (
        .clk, .rst,
        .in_data  (q_5),
        .in_valid (v_5),
        .in_ready (),                           // always, by `coming`
        .out_data (next),
        .out_valid(next_valid),
        .out_ready(next_take)
    );
    /* verilator lint_on PINCONNECTEMPTY */

    assign head_take = head_valid && coming != ($clog2(SHORT+1))'(SHORT);

    always_ff @(posedge clk) begin
        land_q       <= land && !rst;
        land_id_q    <= land_id;
        land_depth_q <= land_depth;
        if (land_q && land_depth_q[16]) any_landed <= 1'b1;

        v[1] <= head_take;
        q[1] <= head;
        for (int i = 2; i <= 4; i++) begin
            v[i] <= v[i-1];
            q[i] <= q[i-1];
        end
        open_2 <= any_landed;
        open_3 <= open_2;
        open_4 <= open_3;
        for (int b = 0; b < 4; b++) begin
            clash_2[b]  <= land_q && land_id_q == {q[1].addr[7:4], 1'(b >> 1), q[1].addr[3:0], 1'(b)};
            there_3[b]  <= {there_2[b][16] && !clash_2[b], there_2[b][15:0]};
            behind_4[b] <= there_3[b][16] && q[3].depth[b] > there_3[b][15:0];
        end
        if (v[4] && q[4].farther) farther <= 1'b1;
        v_5      <= v[4] && stay != 4'd0;
        gone     <= v[4] && stay == 4'd0;
        q_5      <= q[4];
        q_5.mask <= stay;
        count_5  <= v[4] ? 3'(leave_out[0]) + 3'(leave_out[1]) + 3'(leave_out[2]) + 3'(leave_out[3]) : 3'd0;
        skipped  <= skipped + 32'(count_5);
        coming   <= coming + ($clog2(SHORT+1))'(head_take) - ($clog2(SHORT+1))'(gone) - ($clog2(SHORT+1))'(next_take);
        if (tile_start || rst) begin
            any_landed <= 1'b0;
            farther    <= 1'b0;
        end
        if (rst) begin
            v       <= '0;
            v_5     <= 1'b0;
            gone    <= 1'b0;
            count_5 <= 3'd0;
            coming  <= '0;
            skipped <= 32'd0;
        end
    end

    // ---- one pixel after the other -----------------------------------------------------
    // `now.mask` is what is left of the quad.
    wire [3:0] after = now.mask & (now.mask - 4'd1);        // without its lowest
    logic [1:0] k;
    always_comb begin
        k = 2'd3;
        for (int i = 3; i >= 0; i--) if (now.mask[i]) k = 2'(i);
    end

    assign out_valid = (now.mask != 4'd0);
    assign out_id    = {now.addr[7:4], k[1], now.addr[3:0], k[0]};
    assign out_won   = now.won[k];
    assign out_tag   = now.tag;
    assign out_depth = now.depth[k];
    assign next_take = next_valid && (!out_valid || (out_ready && after == 4'd0));
    assign empty     = !in_valid && held == '0 && coming == '0 && !out_valid;

    always_ff @(posedge clk) begin
        if (next_take)                   now <= next;
        else if (out_valid && out_ready) now.mask <= after;
        took <= head_take;
        held <= held + CW'(in_valid) - CW'(took);
        room <= held <= CW'(DEPTH - SPARE);
        if (rst) begin
            now.mask <= 4'd0;
            took     <= 1'b0;
            held     <= '0;
            room     <= 1'b0;
        end
    end

`ifndef SYNTHESIS
    always_ff @(posedge clk) begin
        if (!rst) begin
            assert (!(in_valid && held == CW'(DEPTH))) else $error("tile_quads: a quad too many");
            assert (!(tile_start && (!empty || land || land_q))) else $error("tile_quads: a tile starts before the one before is through");
        end
    end
`endif
endmodule
