// One colour put over another, or combined with it: `s` over `d`, a channel at a time, by one of the ways a
// translucent pixel goes over the tile's (rtl/tile/tile_blend.sv; sim/ref_model/pixel.hpp, over() and combine()).
// A new pixel in every clock, three clocks from in to out. The pipeline has two of these in a row: the first texture with the vertex
// colour and the second texture over that, or the other way round.
//
// All of them are a sum and one product: base + (x * by >> 8). To multiply twice, x is doubled.
//
//   clock 1     the sum's parts chosen, by the function
//   clock 2     the product
//   clock 3     the sum, kept within 0..255
module rast_over (
    input  logic        clk,
    input  logic        on,         // low: d comes out as it was
    input  logic [2:0]  how,        // 0 s in its place, 1 added, 2 blended by the alpha, 3 multiplied, 4 multiplied twice,
                                    // 5 added signed; 6 d blended over s by d's own alpha (decal), 7 all of s added
    input  logic [7:0]  alpha,      // how much of s, for 1 and 2
    input  logic [7:0]  own,        // d's own alpha, for 6
    input  logic [23:0] s,          // red, green, blue
    input  logic [23:0] d,
    output logic [23:0] c           // three clocks later
);
    localparam logic [2:0] REPLACE = 3'd0, ADD = 3'd1, ALPHA = 3'd2, MULTIPLY = 3'd3, MULTIPLY2 = 3'd4, SIGNED = 3'd5, DECAL = 3'd6;

    /* verilator lint_off UNUSEDSIGNAL */
    function automatic logic signed [10:0] share(input logic signed [9:0] x, input logic [8:0] by);
        logic signed [18:0] product;
        product = x * $signed({1'b0, by});
        return product[18:8];
    endfunction
    /* verilator lint_on UNUSEDSIGNAL */

    wire  [8:0]         weight     = 9'(alpha) + 9'(alpha[7]);     // 0..256
    wire  [8:0]         own_weight = 9'(own) + 9'(own[7]);
    logic [7:0]         base_1 [3], base_2 [3];
    logic signed [9:0]  x_1 [3];
    logic [8:0]         by_1 [3];
    logic signed [10:0] share_2 [3];
    logic [7:0]         c_3 [3];

    always_ff @(posedge clk) begin
        for (int k = 0; k < 3; k++) begin
            logic [7:0] from, there;
            logic signed [11:0] sum;
            from  = s[8*k +: 8];
            there = d[8*k +: 8];
            unique case (how)
                REPLACE:   begin base_1[k] <= 8'd0;  x_1[k] <= $signed({2'b00, from});           by_1[k] <= 9'd256; end
                ADD:       begin base_1[k] <= there; x_1[k] <= $signed({2'b00, from});           by_1[k] <= weight; end
                ALPHA:     begin base_1[k] <= there; x_1[k] <= 10'(from) - 10'(there);           by_1[k] <= weight; end
                MULTIPLY:  begin base_1[k] <= 8'd0;  x_1[k] <= $signed({2'b00, there});          by_1[k] <= 9'(from) + 9'd1; end
                MULTIPLY2: begin base_1[k] <= 8'd0;  x_1[k] <= $signed({1'b0, there, 1'b0});     by_1[k] <= 9'(from) + 9'd1; end
                SIGNED:    begin base_1[k] <= there; x_1[k] <= $signed({{3{!from[7]}}, from[6:0]}); by_1[k] <= 9'd256; end   // less 128
                DECAL:     begin base_1[k] <= from;  x_1[k] <= 10'(there) - 10'(from);           by_1[k] <= own_weight; end
                default:   begin base_1[k] <= there; x_1[k] <= $signed({2'b00, from});           by_1[k] <= 9'd256; end
            endcase
            if (!on) begin
                base_1[k] <= there;
                by_1[k]   <= 9'd0;
            end
            share_2[k] <= share(x_1[k], by_1[k]);
            base_2[k]  <= base_1[k];
            sum = 12'(share_2[k]) + $signed({4'd0, base_2[k]});
            c_3[k] <= sum[11] ? 8'd0 : (sum[10:8] != 3'd0) ? 8'd255 : sum[7:0];
        end
    end

    assign c = {c_3[2], c_3[1], c_3[0]};
endmodule
