// Framebuffer registers, a target on the register bus.
//
//   +0x00 FB_CTRL    read/write  [0] 1: show the framebuffer, 0: show the test pattern; after a reset SHOW_AT_START
//   +0x04 FB_BASE    read/write  [23:0] memory word address of the top left pixel;
//                                takes effect at the start of the next frame; after a reset BASE_AT_START
//   +0x08 FB_STATUS  read        [0] a line arrived too late since this was last cleared
//                    write       [0] 1: clear it
//   +0x0C FB_SIZE    read only   [31:16] height, [15:0] width, in pixels
//   +0x10 FB_STRIDE  read only   memory words from one line's start to the next
//
// Keep this table in step with sw/host/hostlink.py.
//
// A pixel is one 16-bit memory word, RGB565; pixel (x, y) is at
// FB_BASE + y * stride + x. The words between a line's end and the next
// line's start are not shown.
module fb_regs #(
    parameter int unsigned WIDTH  = 640,
    parameter int unsigned HEIGHT = 480,
    parameter int unsigned STRIDE = WIDTH,
    parameter int unsigned AW     = 24,
    parameter bit            SHOW_AT_START = 1'b0,
    parameter logic [AW-1:0] BASE_AT_START = '0
) (
    input  logic          clk,
    input  logic          rst,        // synchronous, active high

    input  logic          bus_valid,  // already qualified with this target's address range
    input  logic          bus_write,
    input  logic [7:0]    bus_addr,
    input  logic [31:0]   bus_wdata,
    output logic          bus_ready,
    output logic [31:0]   bus_rdata,

    output logic          show,
    output logic [AW-1:0] base,
    input  logic          overrun     // one clock: a line arrived too late
);
    localparam logic [7:0] A_CTRL   = 8'h00;
    localparam logic [7:0] A_BASE   = 8'h04;
    localparam logic [7:0] A_STATUS = 8'h08;
    localparam logic [7:0] A_SIZE   = 8'h0C;
    localparam logic [7:0] A_STRIDE = 8'h10;

    logic late;

    always_ff @(posedge clk) begin
        if (rst) begin
            show <= SHOW_AT_START;
            base <= BASE_AT_START;
            late <= 1'b0;
        end else begin
            if (bus_valid && bus_write) begin
                unique case (bus_addr)
                    A_CTRL:   show <= bus_wdata[0];
                    A_BASE:   base <= bus_wdata[AW-1:0];
                    A_STATUS: if (bus_wdata[0]) late <= 1'b0;
                    default:  ;
                endcase
            end
            if (overrun) late <= 1'b1;  // wins over a clear in the same clock
        end
    end

    assign bus_ready = 1'b1;

    always_comb begin
        unique case (bus_addr)
            A_CTRL:   bus_rdata = {31'd0, show};
            A_BASE:   bus_rdata = 32'(base);
            A_STATUS: bus_rdata = {31'd0, late};
            A_SIZE:   bus_rdata = {16'(HEIGHT), 16'(WIDTH)};
            A_STRIDE: bus_rdata = 32'(STRIDE);
            default:  bus_rdata = '0;
        endcase
    end

    wire _unused = &{1'b0, bus_wdata[31:AW]};
endmodule
