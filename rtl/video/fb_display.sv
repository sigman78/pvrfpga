// Framebuffer display, on the pixel clock: shows the picture in the line
// buffer, one framebuffer pixel per display pixel, and tells the system-clock
// side which line to fetch next.
//
// The line buffer has two halves; line n is read from half n[0]. While it is
// on screen, line n+1 is fetched into the other half, so it has one display
// line of time (32 us at 640x480) to arrive. Line 0 is asked for one display
// line before the top of the picture.
//
// With each request goes the line's place in the framebuffer, as a number of
// words from the top left: this side has a slow clock and simply adds STRIDE
// for every line, which saves the fast side a multiplication. STRIDE is the
// distance in words between the starts of two lines; it may be more than the
// width (see rtl/pvr_core.sv for why it is 1024 there).
//
// Pixels are 16 bits, RGB565: red in [15:11], green in [10:5], blue in [4:0].
// Each colour is widened to 8 bits by repeating its top bits below, so that
// full scale stays full scale.
//
// The line buffer answers one clock after its address, so everything that
// travels with the pixel (data enable, sync, the alternative picture) is
// delayed by one clock here to stay aligned.
module fb_display #(
    parameter int unsigned H_ACTIVE = 640,
    parameter int unsigned V_ACTIVE = 480,
    parameter int unsigned V_TOTAL  = 525,
    parameter int unsigned STRIDE   = H_ACTIVE,
    parameter int unsigned XW       = 10,
    parameter int unsigned YW       = 10,

    localparam int unsigned CW    = $clog2(H_ACTIVE),            // framebuffer column
    localparam int unsigned OW    = $clog2(STRIDE * V_ACTIVE)    // word offset in the framebuffer
) (
    input  logic          clk,        // pixel clock
    input  logic          rst,        // synchronous, active high

    input  logic          show,       // 1: show the framebuffer, 0: the alternative picture

    // From video_timing
    input  logic [XW-1:0] x,
    input  logic [YW-1:0] y,
    input  logic          de,
    input  logic          hsync,
    input  logic          vsync,
    // The alternative picture (the test pattern), valid with x and y
    input  logic [7:0]    alt_r,
    input  logic [7:0]    alt_g,
    input  logic [7:0]    alt_b,

    // To the system-clock side, through cdc_event
    output logic          fetch_send,   // one clock: fetch the line described by the next three
    output logic          fetch_first,  // it is line 0
    output logic          fetch_half,   // half of the line buffer it goes into
    output logic [OW-1:0] fetch_offset, // words from the top left of the framebuffer to its start

    // Line buffer read port
    output logic [CW:0]   buf_addr,   // {half, column}
    input  logic [15:0]   buf_data,   // one clock after buf_addr

    // The picture, one clock later than x, y, de
    output logic [7:0]    r,
    output logic [7:0]    g,
    output logic [7:0]    b,
    output logic          de_out,
    output logic          hsync_out,
    output logic          vsync_out
);
    if (V_TOTAL < V_ACTIVE + 1 || STRIDE < H_ACTIVE) begin : g_check
        $error("fb_display: the picture needs at least 1 blank line, and a stride of at least its width");
    end

    // ---- which line to fetch --------------------------------------------------
    // At the start of display line n: fetch line n+1, if there is one.
    // At the start of the display line before the top: fetch line 0.
    always_ff @(posedge clk) begin
        if (rst) begin
            fetch_send <= 1'b0;
        end else begin
            fetch_send <= 1'b0;
            if (x == '0) begin
                if (y == YW'(V_TOTAL - 1)) begin
                    fetch_send   <= 1'b1;
                    fetch_first  <= 1'b1;
                    fetch_half   <= 1'b0;
                    fetch_offset <= '0;
                end else if (y < YW'(V_ACTIVE - 1)) begin
                    fetch_send   <= 1'b1;
                    fetch_first  <= 1'b0;
                    fetch_half   <= !y[0];   // line y + 1 is odd when y is even
                    fetch_offset <= fetch_offset + OW'(STRIDE);
                end
            end
        end
    end

    // ---- read ------------------------------------------------------------------
    // Framebuffer line y, column x: half y[0], column x.
    assign buf_addr = {y[0], CW'(x)};

    logic       show_q;
    logic [7:0] alt_r_q, alt_g_q, alt_b_q;

    always_ff @(posedge clk) begin
        show_q    <= show;
        alt_r_q   <= alt_r;
        alt_g_q   <= alt_g;
        alt_b_q   <= alt_b;
        de_out    <= de;
        hsync_out <= hsync;
        vsync_out <= vsync;
    end

    always_comb begin
        if (!de_out) begin
            {r, g, b} = '0;
        end else if (show_q) begin
            r = {buf_data[15:11], buf_data[15:13]};
            g = {buf_data[10:5],  buf_data[10:9]};
            b = {buf_data[4:0],   buf_data[4:2]};
        end else begin
            r = alt_r_q;
            g = alt_g_q;
            b = alt_b_q;
        end
    end
endmodule
