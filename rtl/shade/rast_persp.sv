// The division for perspective: a pixel's texture coordinates, u = S / Q
// and v = T / Q, for a new pixel in every clock, in texels of the MIP level
// that the pixel is drawn from.
//
// S, T and Q are what the rasteriser steps across a triangle: u/w, v/w and
// 1/w, which change evenly on the screen where u and v themselves do not
// (w is the distance from the eye). The result is 4096 * S / Q texels, in
// sixteenths of a texel, signed: 14 bits of texel (below 0 and beyond the
// texture's size too: what is seen there is for shade_pipe.sv to say) and 4
// of fraction. sim/models/raster_model.py has the same steps as
// `perspective`, and keeps the lowest 12 bits of them.
//
// Dividing is slow and multiplying is not, so there is one division, for
// 1 / Q, and two multiplications by it. And the division is kept small by
// first bringing Q to a fixed size:
//
//   clock 1       n: the number of zero bits above Q's first 1 (31 if Q
//                 has no 1 at all, or only the last)
//   clock 2       Q, S and T shifted left by n. Of Q that leaves a 1 and
//                 the 15 bits below it, the rest is dropped; of S and T
//                 the 18 bits from bit 32 down (they are signed, and
//                 their sign is bit 32).
//   clocks 3..18  r = 2**31 / (the 16 bits of Q), rtl/shade/rast_recip.sv:
//                 32768 .. 65536
//   clock 19      S's and T's 18 bits times r, one multiplier block each.
//                 Bits 33..16 of the products are u and v.
//   clock 20      u and v shifted right by the level: from here on
//                 they count in texels of that level
//
// Shifting Q and S by the same n changes nothing about S / Q, which is why
// that is free. It is also what a floating point number does: n is the
// exponent, the 16 bits are the mantissa.
//
// The level comes with the pixel (rtl/shade/rast_level.sv works it out, before the pixel is here) and waits for the division.
//
// How good: exact when Q is a power of two (r is then 65536, everything
// else is shifts), which is so for every triangle without perspective, as
// the rasteriser then sets Q to 2**28. Otherwise up to a sixteenth of a
// texel too small, and one part in 32768 of the result off either way.
// The result must be below 4096 texels either way, or it wraps around.
module rast_persp (
    input  logic        clk,

    input  logic [31:0] s,          // signed
    input  logic [31:0] t,          // signed
    input  logic [31:0] q,          // not signed; 0 is taken as 1
    input  logic [3:0]  level_in,   // the texture's MIP level to draw from
    input  logic [31:0] sb,         // another place, of the same pixel, with the same Q: the same for it
    input  logic [31:0] tb,
    input  logic [3:0]  levelb_in,

    output logic [4:0]  n,          // a clock later: how far Q is shifted,
    output logic [16:0] r,          // 18 clocks later: its reciprocal; both for rast_persp_color.sv
    output logic signed [17:0] u,   // 20 clocks later: sixteenths of a texel of the level
    output logic signed [17:0] v,
    output logic [3:0]  level,      // with them: level_in
    output logic signed [17:0] ub,
    output logic signed [17:0] vb,
    output logic [3:0]  levelb
);
    localparam int unsigned DIV = 16;   // clocks the reciprocal takes

    // A signed 32-bit number shifted left by n, bits 32..15 of it.
    /* verilator lint_off UNUSEDSIGNAL */
    function automatic logic signed [17:0] window(input logic [31:0] x, input logic [4:0] by);
        logic [63:0] shifted;
        shifted = {{32{x[31]}}, x} << by;
        return shifted[32:15];
    endfunction
    /* verilator lint_on UNUSEDSIGNAL */

    // Clock 1.
    logic [4:0]  zeros;
    logic [4:0]  n_1;
    logic [31:0] s_1, t_1, q_1, sb_1, tb_1;

    leading_zeros u_zeros (
        .x(q),
        .n(zeros)
    );

    // Clock 2.
    /* verilator lint_off UNUSEDSIGNAL */
    wire  [31:0] q_shifted = q_1 << n_1;     // its top bit is 1, unless Q is 0: taken as 1 either way
    /* verilator lint_on UNUSEDSIGNAL */
    logic [14:0] mantissa_2;

    // The level waits for the division: [19] is 19 clocks after it came in.
    logic [3:0]  level_19, levelb_19;
    delay_line #(.WIDTH(8), .DELAY(19)) u_level (.clk, .in({level_in, levelb_in}), .out({level_19, levelb_19}));

    // S and T wait for the reciprocal: [k] is k clocks after clock 2.
    logic signed [17:0] sw [0:DIV];
    logic signed [17:0] tw [0:DIV];
    logic signed [17:0] sbw [0:DIV];
    logic signed [17:0] tbw [0:DIV];

    assign n = n_1;

    rast_recip u_recip (
        .clk     (clk),
        .mantissa(mantissa_2),
        .r       (r)
    );

    // Clock 19.
    /* verilator lint_off UNUSEDSIGNAL */
    wire signed [35:0] su = sw[DIV] * $signed({1'b0, r});
    wire signed [35:0] tv = tw[DIV] * $signed({1'b0, r});
    wire signed [35:0] sub = sbw[DIV] * $signed({1'b0, r});
    wire signed [35:0] tvb = tbw[DIV] * $signed({1'b0, r});
    /* verilator lint_on UNUSEDSIGNAL */
    logic signed [17:0] u_19, v_19, ub_19, vb_19;

    always_ff @(posedge clk) begin
        n_1 <= zeros;
        s_1 <= s;
        t_1 <= t;
        q_1 <= q;
        sb_1 <= sb;
        tb_1 <= tb;

        mantissa_2 <= q_shifted[30:16];
        sw[0]      <= window(s_1, n_1);
        tw[0]      <= window(t_1, n_1);
        sbw[0]     <= window(sb_1, n_1);
        tbw[0]     <= window(tb_1, n_1);
        for (int k = 1; k <= DIV; k++) begin
            sw[k] <= sw[k-1];
            tw[k] <= tw[k-1];
            sbw[k] <= sbw[k-1];
            tbw[k] <= tbw[k-1];
        end

        u_19 <= su[33:16];
        v_19 <= tv[33:16];
        ub_19 <= sub[33:16];
        vb_19 <= tvb[33:16];

        u     <= u_19 >>> level_19;
        v     <= v_19 >>> level_19;
        level <= level_19;
        ub     <= ub_19 >>> levelb_19;
        vb     <= vb_19 >>> levelb_19;
        levelb <= levelb_19;
    end
endmodule
