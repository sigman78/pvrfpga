// A pixel's second texture over what the first one gave: `s` over `d`, by
// one of the six ways a translucent pixel goes over the tile's
// (rtl/tile/tile_blend.sv; sim/ref_model/pixel.hpp, over()). A new pixel in every
// clock, four clocks from in to out.
//
// All of them are a sum and one product: base + (x * by >> 8). To multiply twice, x is doubled.
//
//   clock 1     s's alpha times its material's
//   clock 2     the sum's parts chosen, by the function
//   clock 3     the product
//   clock 4     the sum, kept within 0..255
//
// The alpha that comes out is d's. Without a second texture (`on` low) d comes out as it was.
module rast_over (
    input  logic        clk,
    input  logic        on,
    input  logic [2:0]  how,        // 0 in its place, 1 added, 2 blended by the alpha, 3 multiplied, 4 multiplied twice, 5 added signed
    input  logic [7:0]  alpha,      // the second material's
    input  logic [31:0] s,          // alpha, red, green, blue
    input  logic [31:0] d,
    output logic [31:0] c           // four clocks later
);
    localparam logic [2:0] REPLACE = 3'd0, ADD = 3'd1, ALPHA = 3'd2, MULTIPLY = 3'd3, MULTIPLY2 = 3'd4;

    /* verilator lint_off UNUSEDSIGNAL */
    function automatic logic signed [10:0] share(input logic signed [9:0] x, input logic [8:0] by);
        logic signed [18:0] product;
        product = x * $signed({1'b0, by});
        return product[18:8];
    endfunction
    function automatic logic [7:0] both(input logic [7:0] a, input logic [7:0] b);     // a (b + 1) / 256
        logic [16:0] product;
        product = {9'd0, a} * {8'd0, 9'(b) + 9'd1};
        return product[15:8];
    endfunction
    /* verilator lint_on UNUSEDSIGNAL */

    logic               on_1;
    logic [2:0]         how_1;
    logic [7:0]         alpha_1;
    logic [23:0]        s_1;
    logic [31:0]        d_1;
    wire  [8:0]         weight = 9'(alpha_1) + 9'(alpha_1[7]);     // 0..256

    logic [7:0]         a_2, a_3, a_4;
    logic [7:0]         base_2 [3], base_3 [3];
    logic signed [9:0]  x_2 [3];
    logic [8:0]         by_2 [3];
    logic signed [10:0] share_3 [3];
    logic [7:0]         c_4 [3];

    always_ff @(posedge clk) begin
        on_1    <= on;
        how_1   <= how;
        alpha_1 <= both(s[31:24], alpha);
        s_1     <= s[23:0];
        d_1     <= d;

        a_2 <= d_1[31:24];
        a_3 <= a_2;
        a_4 <= a_3;
        for (int k = 0; k < 3; k++) begin
            logic [7:0] from, there;
            logic signed [11:0] sum;
            from  = s_1[8*k +: 8];
            there = d_1[8*k +: 8];
            unique case (how_1)
                REPLACE:   begin base_2[k] <= 8'd0;  x_2[k] <= $signed({2'b00, from});           by_2[k] <= 9'd256; end
                ADD:       begin base_2[k] <= there; x_2[k] <= $signed({2'b00, from});           by_2[k] <= weight; end
                ALPHA:     begin base_2[k] <= there; x_2[k] <= 10'(from) - 10'(there);           by_2[k] <= weight; end
                MULTIPLY:  begin base_2[k] <= 8'd0;  x_2[k] <= $signed({2'b00, there});          by_2[k] <= 9'(from) + 9'd1; end
                MULTIPLY2: begin base_2[k] <= 8'd0;  x_2[k] <= $signed({1'b0, there, 1'b0});     by_2[k] <= 9'(from) + 9'd1; end
                default:   begin base_2[k] <= there; x_2[k] <= $signed({{3{!from[7]}}, from[6:0]}); by_2[k] <= 9'd256; end   // less 128
            endcase
            if (!on_1) begin
                base_2[k] <= there;
                by_2[k]   <= 9'd0;
            end
            share_3[k] <= share(x_2[k], by_2[k]);
            base_3[k]  <= base_2[k];
            sum = 12'(share_3[k]) + $signed({4'd0, base_3[k]});
            c_4[k] <= sum[11] ? 8'd0 : (sum[10:8] != 3'd0) ? 8'd255 : sum[7:0];
        end
    end

    assign c = {a_4, c_4[2], c_4[1], c_4[0]};
endmodule
