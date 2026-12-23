// The bilinear filter: the weighted mean of the four texels around a
// place, for each of the four channels. A new one in every clock.
//
// The four are first widened to 8 bits a channel, then blended by the
// fraction of u, the upper two and the lower two, and those by the fraction of v. With both fractions 0 what comes out is the
// first texel. The arithmetic is the reference model's, texel() in sim/ref_model/pixel.hpp.
//
//   clock 1     widened; the right texel's channel less the left's
//   clock 2     blended by the fraction of u: an upper and a lower colour
//   clock 3     the lower less the upper
//   clock 4     blended by the fraction of v
//
// There are two in shade_pipe.sv, one for each of the two MIP levels of a trilinear pixel.
module rast_bilinear (
    input  logic             clk,
    input  logic [3:0][15:0] texel,     // upper left, upper right, lower left, lower right ([0] the first)
    input  logic [1:0]       how,       // with them, what their words are: 0 RGB565, 1 ARGB1555, 2 ARGB4444
    input  logic [3:0]       fu,        // a clock after them: how far to the right, in sixteenths
    input  logic [3:0]       fv,        // three clocks after them: how far down
    output logic [3:0][7:0]  color      // four clocks after them: blue, green, red, alpha
);
    // A texel's word as alpha, red, green and blue with 8 bits each; without an alpha it is 255.
    function automatic logic [31:0] expand(input logic [1:0] form, input logic [15:0] c);
        return form[0] ? {{8{c[15]}}, c[14:10], c[14:12], c[9:5], c[9:7], c[4:0], c[4:2]}
             : form[1] ? {{2{c[15:12]}}, {2{c[11:8]}}, {2{c[7:4]}}, {2{c[3:0]}}}
             :           {8'hFF, c[15:11], c[15:13], c[10:5], c[10:9], c[4:0], c[4:2]};
    endfunction

    function automatic logic signed [17:0] times(input logic signed [13:0] d, input logic [3:0] f);
        return (f[0] ? 18'(d)       : 18'sd0) + (f[1] ? 18'(d) <<< 1 : 18'sd0)
             + (f[2] ? 18'(d) <<< 2 : 18'sd0) + (f[3] ? 18'(d) <<< 3 : 18'sd0);
    endfunction

    /* verilator lint_off UNUSEDSIGNAL */
    function automatic logic [11:0] lerp_u(input logic [7:0] from, input logic signed [8:0] gap, input logic [3:0] f);
        logic signed [17:0] sum;
        sum = 18'({from, 4'd0}) + times(14'(gap), f);
        return sum[11:0];
    endfunction

    function automatic logic [7:0] lerp_v(input logic [11:0] from, input logic signed [13:0] gap, input logic [3:0] f);
        logic signed [17:0] sum;
        sum = 18'({from, 4'd0}) + times(gap, f) + 18'sd128;
        return sum[15:8];
    endfunction
    /* verilator lint_on UNUSEDSIGNAL */

    logic [3:0][31:0] wide;
    always_comb for (int k = 0; k < 4; k++) wide[k] = expand(how, texel[k]);

    logic signed [8:0]  gapu_1 [4], gapl_1 [4];
    logic [7:0]         leftu_1 [4], leftl_1 [4];
    logic [11:0]        upper_2 [4], lower_2 [4];
    logic signed [13:0] gap_3 [4];
    logic [11:0]        up_3 [4];

    always_ff @(posedge clk) begin
        for (int ch = 0; ch < 4; ch++) begin
            gapu_1[ch]  <= $signed({1'b0, wide[1][8*ch +: 8]}) - $signed({1'b0, wide[0][8*ch +: 8]});
            gapl_1[ch]  <= $signed({1'b0, wide[3][8*ch +: 8]}) - $signed({1'b0, wide[2][8*ch +: 8]});
            leftu_1[ch] <= wide[0][8*ch +: 8];
            leftl_1[ch] <= wide[2][8*ch +: 8];
            upper_2[ch] <= lerp_u(leftu_1[ch], gapu_1[ch], fu);
            lower_2[ch] <= lerp_u(leftl_1[ch], gapl_1[ch], fu);
            gap_3[ch]   <= $signed({2'd0, lower_2[ch]}) - $signed({2'd0, upper_2[ch]});
            up_3[ch]    <= upper_2[ch];
            color[ch]   <= lerp_v(up_3[ch], gap_3[ch], fv);
        end
    end
endmodule
