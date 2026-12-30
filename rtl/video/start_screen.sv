// The start screen: after a reset it writes a picture into the memory, once, and is then done for good. The picture is
// what the framebuffer holds until a program draws something else: the project's name in large dots with a
// gradient from white to light blue, under each letter a section of a bar in one of the Spectrum's
// colours, in steps from dark to full, and a dotted border of one pixel around the screen.
//
//   x  100 + 64 n   letter n, seven dots of 8 pixels wide, and a dot of space
//   y  176          the letters, twelve dots of 8 lines high
//      288          the bar, 8 lines at full brightness and 8 at three quarters
//
// The picture is 640x480 words of RGB565, 1024 words from one line's start to the next, from the word address BASE, a multiple of
// 2^19. So an address is just {BASE's top bits, y, x}.
// sim/models/start_screen_model.py has the same picture in Python, for the tests and to look at.
//
// A word is written every two clocks at best: `req_ready`, which comes late in the clock, ends a request and does nothing
// else. In the clock after that everything moves up by a stage. That makes 7.4 ms and some for the memory's refresh and rows.
module start_screen #(
    parameter int unsigned   AW   = 24,
    parameter logic [AW-1:0] BASE = '0
) (
    input  logic          clk,
    input  logic          rst,        // synchronous, active high

    output logic          busy,       // from the reset until the last word is taken

    // Memory, writes only (to a port of mem_arbiter)
    output logic          req_valid,
    input  logic          req_ready,
    output logic [AW-1:0] req_addr,
    output logic [15:0]   req_wdata
);
    localparam logic [9:0] WIDTH  = 10'd640;
    localparam logic [8:0] HEIGHT = 9'd480;
    localparam logic [15:0] BLACK = 16'h0000, BORDER = {5'd24, 6'd48, 5'd24};

    if (AW < 20 || BASE[18:0] != '0) begin : g_check
        $error("start_screen: BASE must be a multiple of 2^19");
    end

    // ---- the letters -------------------------------------------------------------
    // Twelve rows of dots each, the top one first, and of a row the leftmost dot: bit 6.
    typedef logic [11:0][6:0] letter_t;
    localparam letter_t P = {7'b0000000, 7'b0000000, 7'b1101110, 7'b1110011, 7'b1100011, 7'b1100011,
                             7'b1100011, 7'b1110011, 7'b1101110, 7'b1100000, 7'b1100000, 7'b1100000};
    localparam letter_t V = {7'b0000000, 7'b0000000, 7'b1100011, 7'b1100011, 7'b1100011, 7'b1100011,
                             7'b0110110, 7'b0110110, 7'b0011100, 7'b0000000, 7'b0000000, 7'b0000000};
    localparam letter_t R = {7'b0000000, 7'b0000000, 7'b1101110, 7'b1110011, 7'b1100000, 7'b1100000,
                             7'b1100000, 7'b1100000, 7'b1100000, 7'b0000000, 7'b0000000, 7'b0000000};
    localparam letter_t F = {7'b0011110, 7'b0110011, 7'b0110000, 7'b1111100, 7'b0110000, 7'b0110000,
                             7'b0110000, 7'b0110000, 7'b0110000, 7'b0000000, 7'b0000000, 7'b0000000};
    localparam letter_t G = {7'b0000000, 7'b0000000, 7'b0111011, 7'b1100111, 7'b1100011, 7'b1100011,
                             7'b1100011, 7'b1100111, 7'b0111011, 7'b0000011, 7'b1100011, 7'b0111110};
    localparam letter_t A = {7'b0000000, 7'b0000000, 7'b0111110, 7'b0000011, 7'b0111111, 7'b1100011,
                             7'b1100011, 7'b1100111, 7'b0111011, 7'b0000000, 7'b0000000, 7'b0000000};

    // The dots of a row of letter `n`, counted from 1: 0 is no letter.
    function automatic logic [6:0] dots_of(input logic [2:0] n, input logic [3:0] row);
        letter_t letter;
        unique case (n)
            3'd1, 3'd5: letter = P;
            3'd2:       letter = V;
            3'd3:       letter = R;
            3'd4:       letter = F;
            3'd6:       letter = G;
            3'd7:       letter = A;
            default:    letter = '0;
        endcase
        return (row < 4'd12) ? letter[4'd11 - row] : '0;
    endfunction

    // ---- which pixel, and where it lies in the block of letters and bar -----------------
    wire step = !req_valid;     // everything moves up by a stage

    logic       more;           // x, y is a pixel still to come
    logic [9:0] x;
    logic [8:0] y;

    // The block begins at 100, 176; with these added at 128, 256, so that the upper bits say whether it is one of its pixels, and
    // which letter it belongs to.
    wire [9:0] bx = x + 10'd28;
    wire [9:0] by = {1'b0, y} + 10'd80;
    wire _unused = &{1'b0, bx[2:0], by[1:0]};       // (nothing is finer than a dot, and the gradient than four lines)

    // Stage 1
    logic       s1_valid, s1_border;
    logic [9:0] s1_x;
    logic [8:0] s1_y;
    logic [2:0] s1_n;           // which letter, from 1; 0: none
    logic [2:0] s1_column;      // of dots; 7 is the space behind the letter
    logic [6:2] s1_line;        // in the block, by fours

    // Stage 2
    logic       s2_valid, s2_border, s2_letter, s2_bar;
    logic [9:0] s2_x;
    logic [8:0] s2_y;
    logic [2:0] s2_n;
    logic [4:0] s2_red, s2_level;
    logic [5:0] s2_green;

    wire [4:0] shade = s1_line[6:2];                              // of the letters: 0 at the top, 23 at the bottom
    wire [4:0] full  = {s1_column + 3'd1, 2'b11};                 // of the bar: 7, 11, ... 31
    wire [6:0] dots  = dots_of(s1_n, s1_line[6:3]);

    always_ff @(posedge clk) begin
        if (rst) begin
            busy      <= 1'b1;
            more      <= 1'b1;
            x         <= '0;
            y         <= '0;
            s1_valid  <= 1'b0;
            s2_valid  <= 1'b0;
            req_valid <= 1'b0;
        end else begin
            busy <= more || s1_valid || s2_valid || req_valid;
            if (step) begin
                req_valid <= s2_valid;
                s2_valid  <= s1_valid;
                s1_valid  <= more;
                if (x != WIDTH - 1'b1) begin
                    x <= x + 1'b1;
                end else begin
                    x <= '0;
                    y <= y + 1'b1;
                    if (y == HEIGHT - 1'b1) more <= 1'b0;
                end
            end else if (req_ready) begin
                req_valid <= 1'b0;
            end
        end
    end

    always_ff @(posedge clk) begin
        if (step) begin
            s1_x      <= x;
            s1_y      <= y;
            // Every fourth pixel. Along the border x + y grows or falls by one from pixel to pixel, at the corners too.
            s1_border <= (x == '0 || x == WIDTH - 1'b1 || y == '0 || y == HEIGHT - 1'b1) && x[1:0] + y[1:0] == 2'd0;
            s1_n      <= (by[9:7] == 3'd2 && bx[9:6] >= 4'd2 && bx[9:6] <= 4'd8) ? 3'(bx[9:6] - 4'd1) : 3'd0;
            s1_column <= bx[5:3];
            s1_line   <= by[6:2];

            s2_x      <= s1_x;
            s2_y      <= s1_y;
            s2_border <= s1_border;
            s2_n      <= s1_n;
            s2_letter <= (s1_column != 3'd7) && dots[3'd6 - s1_column];
            s2_bar    <= (s1_column != 3'd7) && (s1_n != 3'd0) && (s1_line[6:4] == 3'd7);
            s2_red    <= 5'd31 - 5'((7'(shade) + {1'b0, shade, 1'b0}) >> 2);     // (3/4, written as a sum: `*` would take a multiplier)
            s2_green  <= 6'd63 - 6'(shade[4:1]);
            s2_level  <= s1_line[3] ? full - 5'(full[4:2]) : full;

            req_addr  <= {BASE[AW-1:19], s2_y, s2_x};
            // The Spectrum's numbers for its colours: bit 0 is blue, bit 1 red, bit 2 green.
            req_wdata <= s2_border ? BORDER
                       : s2_letter ? {s2_red, s2_green, 5'd31}
                       : s2_bar    ? {s2_level & {5{s2_n[1]}}, {s2_level, s2_level[4]} & {6{s2_n[2]}}, s2_level & {5{s2_n[0]}}}
                       : BLACK;
        end
    end
endmodule
