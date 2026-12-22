// From 8 bits a channel to the framebuffer's 16-bit colour, with a number
// from a 4 x 4 pattern added in between if the pixel is to be dithered.
//
// What comes out is sim/ref_model/pixel.cpp, to565(). The colour is there a
// clock after its pixel, and stays while `en` is low.
module dither (
    input  logic        clk,
    input  logic        en,
    input  logic [23:0] rgb,        // red highest
    input  logic [1:0]  x,          // the lowest bits of the pixel's place on the screen
    input  logic [1:0]  y,
    input  logic        on,
    output logic [15:0] color
);
    function automatic logic [3:0] bayer(input logic [1:0] row, input logic [1:0] col);
        unique case ({row, col})
            4'h0: return 4'd0;   4'h1: return 4'd8;   4'h2: return 4'd2;   4'h3: return 4'd10;
            4'h4: return 4'd12;  4'h5: return 4'd4;   4'h6: return 4'd14;  4'h7: return 4'd6;
            4'h8: return 4'd3;   4'h9: return 4'd11;  4'hA: return 4'd1;   4'hB: return 4'd9;
            4'hC: return 4'd15;  4'hD: return 4'd7;   4'hE: return 4'd13;  4'hF: return 4'd5;
        endcase
    endfunction

    // The channel, less its own top bits so that 255 stays 255, plus the pattern's number.
    function automatic logic [7:0] add(input logic [7:0] ch, input logic [2:0] less, input logic [2:0] little);
        return ch - {5'd0, less} + {5'd0, little};
    endfunction

    wire [2:0] t = 3'(bayer(y, x) >> 1);       // red and blue lose 3 bits, green 2

    /* verilator lint_off UNUSEDSIGNAL */
    wire [7:0] r = add(rgb[23:16], on ? rgb[23:21] : 3'd0,         on ? t : 3'd0);
    wire [7:0] g = add(rgb[15:8],  on ? {1'b0, rgb[15:14]} : 3'd0, on ? {1'b0, t[2:1]} : 3'd0);
    wire [7:0] b = add(rgb[7:0],   on ? rgb[7:5] : 3'd0,           on ? t : 3'd0);
    /* verilator lint_on UNUSEDSIGNAL */

    always_ff @(posedge clk) if (en) color <= {r[7:3], g[7:2], b[7:3]};
endmodule
