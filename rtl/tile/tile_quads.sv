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
module tile_quads #(
    parameter int unsigned DEPTH = 512          // quads; a power of two
) (
    input  logic             clk,
    input  logic             rst,               // synchronous, active high

    input  logic             in_valid,          // one quad; there must have been room
    input  logic [3:0]       in_mask,           // which of its pixels, at least one: [0] left, [1] right, [2], [3] below
    input  logic [3:0]       in_won,            // goes with each pixel
    input  logic [7:0]       in_addr,           // [3:0] column, [7:4] row, of the tile's 16 x 16 quads
    input  logic [11:0]      in_tag,            // the triangle
    input  logic [3:0][15:0] in_depth,
    output logic             room,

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
        logic [7:0]       addr;
        logic [11:0]      tag;
        logic [3:0][15:0] depth;
    } quad_t;

    logic  head_valid, head_take;
    quad_t head, now;                           // the queue's oldest; the one being taken apart
    logic          took;                        // `head_take`, a clock ago
    logic [CW-1:0] held;                        // in the queue: at least, as one taken is counted a clock late

    /* verilator lint_off PINCONNECTEMPTY */
    fifo_sync #(.WIDTH($bits(quad_t)), .DEPTH(DEPTH)) u_fifo (
        .clk, .rst,
        .in_data  ({in_mask, in_won, in_addr, in_tag, in_depth}),
        .in_valid (in_valid),
        .in_ready (),                           // always, by `room`
        .out_data (head),
        .out_valid(head_valid),
        .out_ready(head_take)
    );
    /* verilator lint_on PINCONNECTEMPTY */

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
    assign head_take = head_valid && (!out_valid || (out_ready && after == 4'd0));
    assign empty     = !in_valid && held == '0 && !out_valid;

    always_ff @(posedge clk) begin
        if (head_take)                   now <= head;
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
        if (!rst) assert (!(in_valid && held == CW'(DEPTH))) else $error("tile_quads: a quad too many");
    end
`endif
endmodule
