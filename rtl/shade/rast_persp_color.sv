// The division for perspective, a pixel's vertex colour and vertex alpha: red, green, blue and alpha, for a new
// pixel in every clock. Each is either linear, a number that changes evenly across the screen, or in perspective: C / Q, where
// C is what changes evenly, the colour times 1 / w, and Q is 1 / w. sim/ref_model/pixel.hpp, perspective_channel(), and
// format.hpp, Record::channel(), have the same steps.
//
// The unit is the sibling project's (https://github.com/sigman78/fpga3d, rtl/rast/rast_persp_color.sv, ATT-07). The difference: here whether a
// part is in perspective belongs to the pixel and travels with it, and a linear one is stopped at 0 and 255 too.
//
// The expensive half of the division is not done here: rast_persp.sv, which divides the texture coordinates of the same
// pixel by the same Q, has n, the zero bits above Q's first 1, and r, the reciprocal of what is left of Q. What is left to
// do for each part is what is done there for S and T, a shift and a product:
//
//   clock 1    C waits, while rast_persp finds n
//   clock 2    n into a register of the part's own; for a linear part 7
//   clock 3    C shifted left by n, and of that the 18 bits from bit 32 down
//   ..19       those wait for r; in clock 19 r goes into a register of the part's own; for a linear part 65536
//   clock 20   the product: its bits 35 to 16 are the colour in 256ths
//   clock 21   to the nearest whole number
//   clock 22   stopped at 0 and 255
//
// A linear part is a number of 16.16, of which bits 25 to 16 are the colour, signed, and the half for rounding is in it already. Shifted by 7
// and times 65536 its bits 25 to 8 come out as they went in, and they are not rounded once more. So there is one way
// for both, and what is chosen is chosen well before it is used, in registers.
module rast_persp_color (
    input  logic             clk,

    input  logic [1:0]       on,       // in perspective: [0] parts 0 to 2, the colour; [1] part 3, the alpha
    input  logic [3:0][31:0] c,        // C, signed; or a linear part, 16.16
    input  logic [4:0]       n,        // rast_persp's, for the same pixel: a clock after `c`,
    input  logic [16:0]      r,        //   and 18 clocks after `c`: 32768 to 65536

    output logic [3:0][7:0]  color     // 22 clocks after `c`
);
    localparam int unsigned WAIT = 16;       // clocks from the shift to the product's numbers

    logic [1:0]       on_1, on_2, on_3, on_18, on_19, on_20;
    logic [3:0][31:0] c_1, c_2;
    logic [3:0][4:0]  n_2;
    logic [3:0][17:0] window_3, window_19;
    logic [3:0][16:0] r_19;

    delay_line #(.WIDTH(4 * 18), .DELAY(WAIT)) u_wait (.clk, .in(window_3), .out(window_19));
    delay_line #(.WIDTH(2), .DELAY(WAIT - 1)) u_wait_on (.clk, .in(on_3), .out(on_18));

    always_ff @(posedge clk) begin
        on_1  <= on;
        on_2  <= on_1;
        on_3  <= on_2;
        on_19 <= on_18;
        on_20 <= on_19;
    end

    for (genvar k = 0; k < 4; k++) begin : g_part
        localparam int unsigned WHICH = (k == 3) ? 1 : 0;
        /* verilator lint_off UNUSEDSIGNAL */
        wire [63:0]         shifted = {{32{c_2[k][31]}}, c_2[k]} << n_2[k];
        logic signed [35:0] product;
        /* verilator lint_on UNUSEDSIGNAL */
        logic signed [11:0] whole;

        always_ff @(posedge clk) begin
            c_1[k]      <= c[k];
            c_2[k]      <= c_1[k];
            n_2[k]      <= on_1[WHICH] ? n : 5'd7;
            window_3[k] <= shifted[32:15];
            r_19[k]     <= on_18[WHICH] ? r : 17'h10000;
            product     <= $signed(window_19[k]) * $signed({1'b0, r_19[k]});
            whole       <= $signed(product[35:24]) + 12'(on_20[WHICH] && product[23]);
            color[k]    <= whole[11] ? 8'd0 : (whole[10:8] != 3'd0) ? 8'd255 : whole[7:0];
        end
    end
endmodule
