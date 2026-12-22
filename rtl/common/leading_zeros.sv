// How many zero bits a 32-bit number has above its first 1: 0 .. 31, and 31
// too if it has no 1 at all, or only the last.
//
// Counted for every four bits first, and then for pairs of neighbours, 8, 16
// and 32 bits wide: the upper one's count if there is a 1 in it, else its
// width and the lower one's count. In binary, adding the width is a 1 in
// front. That is a tree: every bit of `x` is a few cells from the result.
//
// The same written as a loop over the bits, each overruling the ones before,
// became a chain of ten cells in rast_persp.sv, and the worst path of the design
// in four placements of 16 (docs/hist/2026-12-22-leading-zeros.md).
module leading_zeros (
    input  logic [31:0] x,
    output logic [4:0]  n       // in the same clock
);
    // any..[k]: there is a 1 in the k-th group of that many bits, from the
    // right. n..[k]: the zeros above it in the group; all ones if there is none.
    logic [7:0]      any4;
    logic [7:0][1:0] n4;
    logic [3:0]      any8;
    logic [3:0][2:0] n8;
    logic            any16;     // of the upper half; nobody asks about the lower one
    logic [1:0][3:0] n16;

    always_comb begin
        for (int k = 0; k < 8; k++) begin
            any4[k] = |x[4*k +: 4];
            n4[k]   = x[4*k+3] ? 2'd0 : x[4*k+2] ? 2'd1 : x[4*k+1] ? 2'd2 : 2'd3;
        end
        for (int k = 0; k < 4; k++) begin
            any8[k] = any4[2*k+1] || any4[2*k];
            n8[k]   = any4[2*k+1] ? {1'b0, n4[2*k+1]} : {1'b1, n4[2*k]};
        end
        for (int k = 0; k < 2; k++)
            n16[k] = any8[2*k+1] ? {1'b0, n8[2*k+1]} : {1'b1, n8[2*k]};
        any16 = any8[3] || any8[2];
        n     = any16 ? {1'b0, n16[1]} : {1'b1, n16[0]};
    end

`ifdef FORMAL
    // What is proved, for every x: shifted left by n, its first 1 is the top
    // bit, and only zeros have gone out above it. No other n does that. The
    // last bit is taken as 1, so that there always is a first one.
    /* verilator lint_off UNUSEDSIGNAL */
    wire [63:0] f_shifted = {32'd0, x[31:1], 1'b1} << n;
    /* verilator lint_on UNUSEDSIGNAL */

    always_comb begin
        assert (f_shifted[63:32] == '0);
        assert (f_shifted[31]);

        cover (n == 5'd0);
        cover (n == 5'd31 && x == '0);
        cover (n == 5'd31 && x == 32'd1);
    end
`endif
endmodule
