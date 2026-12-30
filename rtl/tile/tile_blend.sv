// The colours of the tiles, 8 bits a channel, and the way a pixel gets into
// them: an opaque one is written, a translucent one goes over the colour
// that is there.
//
// Two tiles of colours. Pixels go into one (`half`); the other is read out
// to the framebuffer, and only there are the colours dithered and cut to 16
// bits: whatever is blended is blended with all its bits.
//
// What a translucent pixel does is sim/ref_model/pixel.cpp, over(): with s its
// own channel, d the one there, w = alpha + (alpha >> 7),
//
//   replace    s                  add        d + (s w >> 8), at most 255
//   modulate   d (s + 1) >> 8     alpha      d + ((s - d) w >> 8)
//   modulate 2x      d (s + 1) >> 7, at most 255
//   add signed       d + s - 128, within 0 .. 255
//
// all of them a sum and one product: base + (x * by >> 8). For modulate 2x, x
// is 2 d; to add signed, x is s - 128 and `by` is 256.
//
// The pixels come out of the pixel pipeline, which cannot wait, in the order
// in which they are to be drawn. From reading a colour to writing it back
// takes six clocks, so a translucent pixel at a place that one of the five
// in front of it is still working on has to wait: that happens at the end
// of a queue here (small triangles on top of each other; the pixels of one
// triangle are all at different places). `room` keeps those on their way in
// the pipeline and those in the queue together to what the queue holds.
//
// Whether a pixel has to wait is worked out a clock before its turn, for the
// register it waits in (`now`, `stuck`): the comparisons, and what follows from
// them for the queue, do not fit into one clock.
//
// Whether a translucent pixel is drawn at all is settled here too
// (sim/ref_model/pipeline.cpp, Shade::tile; docs/design.md, "Cut-outs"). It is if its
// alpha is at least its triangle's reference, and if its depth function holds
// against the depth last written at its place by a translucent pixel before
// it. Those depths are in a memory beside the colours, with a bit that says
// whether there is one: the opaque pixel that every place gets first takes it
// away. Where there is none, Pass 2A's depth test (`won`) is right as it is.
// A pixel that is not drawn writes neither colour nor depth. What this takes
// (the depth, the reference, ...) does not go through the pixel pipeline: it
// waits in a queue of its own, and as nothing overtakes in the pipeline it
// comes out with its pixel.
//
// Stages: 1 the colour's place is at the memory; 2 its word is there; 3 in a
// register; 4 the sum's parts; 5 the product; 6 the sum, which is written.
// The tests: 1 the alpha against the reference; 3 the depth against the one
// there; 4 what follows from them; 5 the pixel goes on, or not.
module tile_blend #(
    parameter int unsigned DEPTH = 64           // the queue; more than the pixel pipeline is long
) (
    input  logic        clk,
    input  logic        rst,                    // synchronous, active high

    input  logic        sent,                   // a pixel goes into the pixel pipeline
    input  logic [15:0] sent_depth,             // its depth, and for a translucent one:
    input  logic [7:0]  sent_ref,               // the least alpha with which it is drawn
    input  logic [1:0]  sent_func,              // the depth function: 0 less, 1 always, 2 less or equal, 3 equal
    input  logic        sent_no_write,          // it leaves the depth there as it was
    input  logic        sent_won,               // the function holds against the opaque depth
    output logic        room,                   // one may
    output logic        busy,                   // pixels in the pipeline, the queue or the stages

    // From the pixel pipeline.
    input  logic        in_valid,
    input  logic [9:0]  in_id,                  // where in the tile
    input  logic        in_over,                // it is translucent
    input  logic [2:0]  in_blend,
    input  logic [7:0]  in_alpha,
    input  logic        in_dither,
    input  logic [23:0] in_rgb,

    // The depth memory's writes, for those who look before shading (rtl/tile/tile_quads.sv).
    output logic        land,
    output logic [9:0]  land_id,
    output logic [16:0] land_depth,             // on top: by a translucent pixel; if not, there is none yet

    input  logic        half,                   // the tile being drawn; changes only while not busy

    // The other tile, to the framebuffer: a colour is there three clocks
    // after its place, counted in clocks with `rd_en` high.
    input  logic        rd_en,
    input  logic [9:0]  rd_id,
    output logic [15:0] rd_color
);
    localparam int unsigned CW = $clog2(DEPTH + 1);
    localparam logic [2:0] ADD = 3'd1, ALPHA = 3'd2, MODULATE = 3'd3, MODULATE2 = 3'd4, SIGNED = 3'd5;      // else: replace

    typedef struct packed {
        logic [9:0]  id;
        logic        over;
        logic [2:0]  blend;
        logic [7:0]  alpha;
        logic        dither;
        logic [23:0] rgb;
    } pixel_t;

    typedef struct packed {
        logic [15:0] depth;
        logic [7:0]  alpha_ref;
        logic [1:0]  func;
        logic        no_write;
        logic        won;
    } tests_t;

    // ---- the queue --------------------------------------------------------------------
    logic   head_valid, pop;
    pixel_t head;
    logic   sent_q;                             // `sent`, a clock ago

    /* verilator lint_off PINCONNECTEMPTY */
    fifo_sync #(.WIDTH($bits(pixel_t)), .DEPTH(DEPTH)) u_queue (
        .clk, .rst,
        .in_data  ({in_id, in_over, in_blend, in_alpha, in_dither, in_rgb}),
        .in_valid (in_valid),
        .in_ready (),                           // always, by `room`
        .out_data (head),
        .out_valid(head_valid),
        .out_ready(pop)
    );
    /* verilator lint_on PINCONNECTEMPTY */

    // Beside it: what the tests need, from when a pixel is sent (a clock later: it comes from afar).
    tests_t head_tests, tests_q;
    always_ff @(posedge clk) tests_q <= {sent_depth, sent_ref, sent_func, sent_no_write, sent_won};
    /* verilator lint_off PINCONNECTEMPTY */
    /* verilator lint_off UNUSEDSIGNAL */
    logic   tests_valid;
    /* verilator lint_on UNUSEDSIGNAL */
    fifo_sync #(.WIDTH($bits(tests_t)), .DEPTH(DEPTH)) u_tests (
        .clk, .rst,
        .in_data  (tests_q),
        .in_valid (sent_q),
        .in_ready (),                           // always, by `room`
        .out_data (head_tests),
        .out_valid(tests_valid),
        .out_ready(pop)
    );
    /* verilator lint_on PINCONNECTEMPTY */

    // (A pixel sent is counted a clock late, and `room` is in a register: two
    // more can come after the count that closes it.)
    logic [CW-1:0] out;                         // sent, and not yet out of the queue
    wire  [CW-1:0] out_next = out + CW'(sent_q) - CW'(pop);
    always_ff @(posedge clk) begin
        sent_q <= sent && !rst;
        out    <= rst ? '0 : out_next;
        room   <= !rst && out_next <= CW'(DEPTH - 3);
    end

    // ---- the stages -------------------------------------------------------------------
    logic   v [1:6];
    pixel_t p [1:5];
    logic [9:0]         id_6;
    logic [24:0]        there_2, there_3;       // the colour there, with its dithering flag on top
    logic [7:0]         base_4 [3], base_5 [3];
    logic signed [9:0]  x_4 [3];
    logic [8:0]         by_4 [3];
    logic signed [10:0] share_5 [3];
    logic [24:0]        word_6;
    tests_t      now_tests, t [1:5];            // the tests' part of each stage's pixel
    logic        there [2:4];                   // its alpha is enough
    logic [16:0] last_2, last_3;                // the depth last written there, and on top whether one was
    logic        last_4, nearer_4, same_4;
    logic        drawn_5;
    logic [16:0] depth_6;
    logic        depth_we_6;

    // The pixel whose turn it is, and whether it must wait.
    pixel_t now;
    logic   now_valid, stuck;
    wire    go = now_valid && !stuck;
    assign  pop = head_valid && (!now_valid || !stuck);

    // Those in stages 1 to 4 are a stage on in the next clock, and `now` is in stage 1 if it goes.
    logic head_clash, now_clash;
    always_comb begin
        head_clash = go && now.id == head.id;
        now_clash  = 1'b0;
        for (int i = 1; i <= 4; i++) begin
            if (v[i] && p[i].id == head.id) head_clash = 1'b1;
            if (v[i] && p[i].id == now.id)  now_clash = 1'b1;
        end
    end

    always_ff @(posedge clk) begin
        if (!now_valid || !stuck) begin
            now       <= head;
            now_tests <= head_tests;
            now_valid <= head_valid && !rst;
            stuck     <= head_valid && head.over && head_clash;
        end else begin
            stuck     <= now_clash;
        end
        if (rst) begin
            now_valid <= 1'b0;
            stuck     <= 1'b0;
        end
    end

    always_comb begin
        busy = sent_q || out != '0 || now_valid;
        for (int i = 1; i <= 6; i++) if (v[i]) busy = 1'b1;
    end

    function automatic logic signed [10:0] share(input logic signed [9:0] x, input logic [8:0] by);
        /* verilator lint_off UNUSEDSIGNAL */
        logic signed [18:0] product;
        /* verilator lint_on UNUSEDSIGNAL */
        product = x * $signed({1'b0, by});
        return product[18:8];
    endfunction

    // The sum, -128 .. 510: below 0 only what is added signed, and there bit 8 is set too.
    function automatic logic [7:0] total(input logic [7:0] base, input logic signed [10:0] part);
        /* verilator lint_off UNUSEDSIGNAL */
        logic signed [10:0] sum;
        /* verilator lint_on UNUSEDSIGNAL */
        sum = $signed({3'b000, base}) + part;
        return sum[10] ? 8'd0 : sum[8] ? 8'd255 : sum[7:0];
    endfunction

    function automatic logic holds(input logic [1:0] func, input logic nearer, input logic same);
        unique case (func)
            2'd0:    return nearer;
            2'd1:    return 1'b1;
            2'd2:    return nearer || same;
            default: return same;
        endcase
    endfunction

    wire [8:0] weight_3 = 9'(p[3].alpha) + 9'(p[3].alpha[7]);

    always_ff @(posedge clk) begin
        v[1] <= go && !rst;
        p[1] <= now;
        for (int i = 2; i <= 6; i++) v[i] <= v[i-1] && !rst;
        for (int i = 2; i <= 5; i++) p[i] <= p[i-1];
        if (!drawn_5) v[6] <= 1'b0;

        // The tests.
        t[1] <= now_tests;
        for (int i = 2; i <= 5; i++) t[i] <= t[i-1];
        there[2]   <= p[1].alpha >= t[1].alpha_ref;
        there[3]   <= there[2];
        there[4]   <= there[3];
        last_3     <= last_2;
        last_4     <= last_3[16];
        nearer_4   <= t[3].depth < last_3[15:0];
        same_4     <= t[3].depth == last_3[15:0];
        drawn_5    <= !p[4].over || (there[4] && (last_4 ? holds(t[4].func, nearer_4, same_4) : t[4].won));
        depth_we_6 <= v[5] && !rst && drawn_5 && !(p[5].over && t[5].no_write);
        depth_6    <= {p[5].over, t[5].depth};  // an opaque one's depth is not looked at
        there_3 <= there_2;
        for (int c = 0; c < 3; c++) begin
            logic [7:0] s, d;
            s = p[3].rgb[8*c +: 8];
            d = there_3[8*c +: 8];
            base_4[c] <= s;
            x_4[c]    <= 10'sd0;
            by_4[c]   <= weight_3;
            if (p[3].over) begin
                unique case (p[3].blend)
                    ADD:       begin base_4[c] <= d;    x_4[c] <= $signed({2'b00, s}); end
                    ALPHA:     begin base_4[c] <= d;    x_4[c] <= $signed({2'b00, s}) - $signed({2'b00, d}); end
                    MODULATE:  begin base_4[c] <= 8'd0; x_4[c] <= $signed({2'b00, d});      by_4[c] <= 9'(s) + 9'd1; end
                    MODULATE2: begin base_4[c] <= 8'd0; x_4[c] <= $signed({1'b0, d, 1'b0}); by_4[c] <= 9'(s) + 9'd1; end
                    SIGNED:    begin base_4[c] <= d;    x_4[c] <= $signed({{3{!s[7]}}, s[6:0]}); by_4[c] <= 9'd256; end
                    default: ;
                endcase
            end
            base_5[c]         <= base_4[c];
            share_5[c]        <= share(x_4[c], by_4[c]);
            word_6[8*c +: 8]  <= total(base_5[c], share_5[c]);
        end
        word_6[24] <= p[5].dither;
        id_6       <= p[5].id;
    end

    // ---- the memories -----------------------------------------------------------------
    logic [24:0] q [2];
    for (genvar h = 0; h < 2; h++) begin : g_half
        wire mine = (half == 1'(h));            // it is the one being drawn
        ram_sync #(.WIDTH(25), .DEPTH(1024), .BYPASS(1'b0)) u_ram (
            .clk, .wr_en(v[6] && mine), .wr_addr(id_6), .wr_data(word_6),
            .rd_en(mine || rd_en), .rd_addr(mine ? p[1].id : rd_id), .rd_data(q[h])
        );
    end
    assign there_2 = q[half];

    assign land       = depth_we_6;
    assign land_id    = id_6;
    assign land_depth = depth_6;

    // The depths, of the tile being drawn only.
    ram_sync #(.WIDTH(17), .DEPTH(1024), .BYPASS(1'b0)) u_depth (
        .clk, .wr_en(depth_we_6), .wr_addr(id_6), .wr_data(depth_6),
        .rd_en(1'b1), .rd_addr(p[1].id), .rd_data(last_2)
    );

    // ---- to the framebuffer -----------------------------------------------------------
    logic [3:0]  at_1, at_2;                    // the lowest bits of the pixel's row and column
    logic [24:0] word_2;
    always_ff @(posedge clk) begin
        if (rd_en) begin
            at_1   <= {rd_id[6:5], rd_id[1:0]};
            at_2   <= at_1;
            word_2 <= q[!half];
        end
    end

    dither u_dither (.clk, .en(rd_en), .rgb(word_2[23:0]), .x(at_2[1:0]), .y(at_2[3:2]), .on(word_2[24]), .color(rd_color));

`ifndef SYNTHESIS
    logic half_before;
    always_ff @(posedge clk) begin
        half_before <= half;
        if (!rst) begin
            assert (!(in_valid && out == '0)) else $error("tile_blend: a pixel that was not sent");
            assert (!(pop && !tests_valid)) else $error("tile_blend: a pixel without what its tests need");
            assert (out <= CW'(DEPTH)) else $error("tile_blend: more pixels than the queue holds");
            assert (!(busy && half != half_before)) else $error("tile_blend: the tile changed under its pixels");
        end
    end
`endif
endmodule
