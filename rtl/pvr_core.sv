// The board-independent system: host port, register bus and its targets,
// SDRAM controller, the video image and the tile renderer (rtl/tile/). The
// frame around the renderer was taken over from the sibling project
// (https://github.com/sigman78/fpga3d; docs/design.md). A board wrapper supplies the clocks
// and resets, connects the serial lines, turns the SDRAM signals into pins and
// sends the image to the display.
//
// Two clocks: clk is the system clock; clk_pix is the pixel clock, used by the
// video timing, the test pattern and the display half of the framebuffer
// (rtl/video/fb_scanout.sv is where the two meet). They need no fixed relation.
//
// Register bus address map (top byte of the 16-bit address picks the target):
//   0x00..  rtl/host/sys_regs.sv   ID, scratch, LEDs, buttons, frame counter
//   0x01..  rtl/mem/mem_regs.sv    word-at-a-time memory access for the PC
//   0x02..  rtl/mem/mem_bist.sv    memory self-test
//   0x03..  rtl/video/fb_regs.sv   framebuffer
//   0x04..  rtl/tile/tile_render.sv  the tile renderer
// Any other address reads as zero and ignores writes.
//
// The PC has two ways to these registers, with the same commands: the serial line, always, and the
// FT232H link where the design has it (FT_LINK; the ft_* ports, docs/ft232h-link.md).
//
// The framebuffer is the size of the image, 640x480 words, with 1024 words
// from one line's start to the next (FB_STRIDE). The SDRAM keeps a row of 512
// words open, and words within the open row move one per clock. With a stride
// of two rows, a tile's 32 pixels of a line never cross a row boundary, and a
// display line crosses exactly one, always at x = 512 - (base mod 512).
//
// After a reset the framebuffer is on and at START_BASE, where rtl/video/start_screen.sv puts a picture first (START_SCREEN). That takes about
// 8 ms, and until then the test pattern is shown. Nobody waits for it: it is one more user of the memory, and then a framebuffer like any other.
module pvr_core #(
    parameter int unsigned CLK_HZ            = 100_000_000,
    parameter int unsigned UART_BAUD         = 1_000_000,
    parameter int unsigned HOST_FIFO_DEPTH   = 4096,
    parameter bit          FT_LINK           = 1'b1,   // 0: without the FT232H link, its outputs idle
    parameter int unsigned FT_FIFO_DEPTH     = 2048,   // each way
    parameter int unsigned FT_READ_CLOCKS    = 4,      // see rtl/host/ft245_bus.sv
    parameter int unsigned SDRAM_CAS_LATENCY = 2,
    parameter int unsigned SDRAM_READ_DELAY  = SDRAM_CAS_LATENCY,
    parameter bit          START_SCREEN      = 1'b1,   // 0: nothing is written, and the test pattern is shown after a reset
    // Video mode, as in rtl/video/video_timing.sv: 640x480 @ 60 Hz. The
    // framebuffer has the same size.
    parameter int unsigned FB_STRIDE = 1024,
    parameter int unsigned H_ACTIVE = 640,
    parameter int unsigned H_FP     = 16,
    parameter int unsigned H_SYNC   = 96,
    parameter int unsigned H_BP     = 48,
    parameter int unsigned V_ACTIVE = 480,
    parameter int unsigned V_FP     = 10,
    parameter int unsigned V_SYNC   = 2,
    parameter int unsigned V_BP     = 33
) (
    input  logic        clk,
    input  logic        rst,           // synchronous to clk, active high
    input  logic        clk_pix,
    input  logic        rst_pix,       // synchronous to clk_pix, active high

    input  logic        uart_rxd,      // asynchronous
    output logic        uart_txd,

    // The FT232H's bus, see boards/ulx3s/ft245_pads.sv. ft_clk is a clock of its own and may stand still.
    input  logic        ft_clk,
    input  logic [7:0]  ft_data_in,
    output logic [7:0]  ft_data_out,
    output logic        ft_data_oe,
    input  logic        ft_rxf_n,
    input  logic        ft_txe_n,
    output logic        ft_rd_n,
    output logic        ft_wr_n,
    output logic        ft_oe_n,

    input  logic [6:0]  buttons,       // asynchronous
    output logic [7:0]  led_value,
    output logic        led_override,

    // The image, on clk_pix. Sync signals are high during the pulse.
    output logic [7:0]  video_r,
    output logic [7:0]  video_g,
    output logic [7:0]  video_b,
    output logic        video_de,
    output logic        video_hsync,
    output logic        video_vsync,

    output logic        sdram_csn,
    output logic        sdram_rasn,
    output logic        sdram_casn,
    output logic        sdram_wen,
    output logic [1:0]  sdram_ba,
    output logic [12:0] sdram_a,
    output logic [1:0]  sdram_dqm,
    output logic [15:0] sdram_dq_out,
    output logic        sdram_dq_oe,
    input  logic [15:0] sdram_dq_in
);
    localparam int unsigned H_TOTAL = H_ACTIVE + H_FP + H_SYNC + H_BP;
    localparam int unsigned V_TOTAL = V_ACTIVE + V_FP + V_SYNC + V_BP;
    localparam int unsigned XW      = $clog2(H_TOTAL);
    localparam int unsigned YW      = $clog2(V_TOTAL);

    // ---- signals from other clocks ---------------------------------------------
    logic [6:0] buttons_s;
    logic       vsync_s, vsync_q;

    sync_ff #(.WIDTH(7)) u_sync_buttons (.clk(clk), .d(buttons), .q(buttons_s));
    // video_vsync comes straight from a register on clk_pix, as a signal sent
    // to another clock must.
    sync_ff #(.WIDTH(1)) u_sync_vsync   (.clk(clk), .d(video_vsync), .q(vsync_s));

    // The frame counter needs one tick per frame; the synchronised pulse lasts
    // many of our clocks, so take its rising edge.
    always_ff @(posedge clk) vsync_q <= vsync_s;
    wire frame_tick = vsync_s && !vsync_q;

    // ---- host ports and register bus -----------------------------------------
    // Two ports, port 0 the serial line and port 1 the FT232H link, and what rtl/host/host_arbiter.sv
    // makes of them: one that asks (bus_*).
    logic [1:0]       port_valid, port_write, port_ready;
    logic [1:0][15:0] port_addr;
    logic [1:0][31:0] port_wdata;
    logic        bus_valid, bus_write, bus_ready;
    logic [15:0] bus_addr;
    logic [31:0] bus_wdata, bus_rdata;
    logic        rx_overflow;

    // The host ports' own reset, two clocks after the others' (behind the memory controller's, below, for the same reason: it
    // stands in a corner, a long way from the reset's register). At the reset's end nothing is asked yet; at its beginning the bridge may
    // hold an access a little longer, whose target is in reset.
    /* verilator lint_off PROCASSINIT */
    logic rst_mem = 1'b1, rst_host = 1'b1;
    /* verilator lint_on PROCASSINIT */
    always_ff @(posedge clk) rst_host <= rst_mem;

    host_uart #(.CLK_HZ(CLK_HZ), .BAUD(UART_BAUD), .FIFO_DEPTH(HOST_FIFO_DEPTH)) u_host (
        .clk        (clk),
        .rst        (rst_host),
        .rxd        (uart_rxd),
        .txd        (uart_txd),
        .bus_valid  (port_valid[0]),
        .bus_write  (port_write[0]),
        .bus_addr   (port_addr[0]),
        .bus_wdata  (port_wdata[0]),
        .bus_ready  (port_ready[0]),
        .bus_rdata  (bus_rdata),
        .rx_overflow(rx_overflow)
    );

    logic ft_rx_byte, ft_tx_byte;
    if (FT_LINK) begin : g_ft
        host_ft245 #(.CLK_HZ(CLK_HZ), .FIFO_DEPTH(FT_FIFO_DEPTH), .READ_CLOCKS(FT_READ_CLOCKS)) u_host_ft (
            .clk, .rst(rst_host),
            .ft_clk, .ft_data_in, .ft_data_out, .ft_data_oe,
            .ft_rxf_n, .ft_txe_n, .ft_rd_n, .ft_wr_n, .ft_oe_n,
            .bus_valid(port_valid[1]),
            .bus_write(port_write[1]),
            .bus_addr (port_addr[1]),
            .bus_wdata(port_wdata[1]),
            .bus_ready(port_ready[1]),
            .bus_rdata(bus_rdata),
            .rx_byte  (ft_rx_byte),
            .tx_byte  (ft_tx_byte)
        );
    end else begin : g_no_ft
        assign {port_valid[1], port_write[1], port_addr[1], port_wdata[1]} = '0;
        assign {ft_data_out, ft_data_oe, ft_rx_byte, ft_tx_byte} = '0;
        assign {ft_rd_n, ft_wr_n, ft_oe_n} = 3'b111;
        wire _unused_ft = &{1'b0, ft_clk, ft_data_in, ft_rxf_n, ft_txe_n, port_ready[1]};
    end

    host_arbiter u_host_arbiter (
        .clk, .rst(rst_host),
        .valid(port_valid), .write(port_write), .addr(port_addr), .wdata(port_wdata), .ready(port_ready),
        .bus_valid, .bus_write, .bus_addr, .bus_wdata, .bus_ready
    );

    // A bridge holds an access until it is answered. Between the bridges and the
    // targets sit two register stages, for the sake of the clock:
    //  - The way there: the access, and which target it is for, come out of flip-flops (tgt_*, sel_*). A target
    //    sees it (tgt_valid) until it takes it, and never twice. Without this stage the way from the arbiter's
    //    choice of port through the choice of target to the memory arbiter was among the slowest in most placements.
    //  - The way back: the clock after that, the bridge gets its answer from flip-flops (bus_done, one read
    //    value per target, and which target it was) instead of through every register's read multiplexer.
    // So an access takes three clocks where nothing makes it wait. The serial line leaves far more between two;
    // the FT232H link brings a word of a block in about 11, two bytes at 15 MB/s.
    logic        tgt_valid, tgt_write;
    logic [15:0] tgt_addr;
    logic [31:0] tgt_wdata;
    logic        sel_sys, sel_mem, sel_bist, sel_fb, sel_pvr, sel_none;
    logic        sys_ready, mem_ready, bist_ready, fb_ready, pvr_ready;
    logic [31:0] sys_rdata, mem_rdata, bist_rdata, fb_rdata, pvr_rdata;
    logic        bus_done, tgt_taken;

    always_ff @(posedge clk) begin
        tgt_valid <= !rst_host && bus_valid && !bus_done && !tgt_taken;
        tgt_write <= bus_write;
        tgt_addr  <= bus_addr;
        tgt_wdata <= bus_wdata;
        sel_sys   <= (bus_addr[15:8] == 8'h00);
        sel_mem   <= (bus_addr[15:8] == 8'h01);
        sel_bist  <= (bus_addr[15:8] == 8'h02);
        sel_fb    <= (bus_addr[15:8] == 8'h03);
        sel_pvr   <= (bus_addr[15:8] == 8'h04);
        sel_none  <= (bus_addr[15:8] > 8'h04);
    end

    assign tgt_taken = tgt_valid && ((sel_sys  && sys_ready)
                                  || (sel_mem  && mem_ready)
                                  || (sel_bist && bist_ready)
                                  || (sel_fb   && fb_ready)
                                  || (sel_pvr  && pvr_ready)
                                  || sel_none);

    logic [4:0]  sel_q;
    logic [31:0] sys_rdata_q, mem_rdata_q, bist_rdata_q, fb_rdata_q, pvr_rdata_q;

    always_ff @(posedge clk) begin
        bus_done     <= !rst_host && tgt_taken;
        sel_q        <= {sel_pvr, sel_fb, sel_bist, sel_mem, sel_sys};
        sys_rdata_q  <= sys_rdata;
        mem_rdata_q  <= mem_rdata;
        bist_rdata_q <= bist_rdata;
        fb_rdata_q   <= fb_rdata;
        pvr_rdata_q  <= pvr_rdata;
    end

    assign bus_ready = bus_done;
    assign bus_rdata = ({32{sel_q[0]}} & sys_rdata_q)
                     | ({32{sel_q[1]}} & mem_rdata_q)
                     | ({32{sel_q[2]}} & bist_rdata_q)
                     | ({32{sel_q[3]}} & fb_rdata_q)
                     | ({32{sel_q[4]}} & pvr_rdata_q);

    sys_regs #(.FT_LINK(FT_LINK)) u_sys_regs (
        .clk         (clk),
        .rst         (rst),
        .bus_valid   (tgt_valid && sel_sys),
        .bus_write   (tgt_write),
        .bus_addr    (tgt_addr),
        .bus_wdata   (tgt_wdata),
        .bus_ready   (sys_ready),
        .bus_rdata   (sys_rdata),
        .buttons     (buttons_s),
        .frame_tick  (frame_tick),
        .rx_overflow (rx_overflow),
        .ft_rx_byte  (ft_rx_byte),
        .ft_tx_byte  (ft_tx_byte),
        .led_value   (led_value),
        .led_override(led_override)
    );

    // ---- memory: seven users, one SDRAM controller -----------------------------
    // rtl/mem/mem_arbiter.sv shares the controller, lowest port first:
    //   0  the display, which must have each line in time
    //   1  the tile renderer's passes
    //   2  its texture cache
    //   3  its flush of finished tiles
    //   4  the start screen, only after a reset
    //   5  the self-test
    //   6  the PC
    // Two pipeline registers, each registered in both directions, keep the
    // logic between flip-flops short enough for a 10 ns clock. One sits
    // between the PC's requests and the arbiter: those come out of the bus
    // address decode late in the clock. The other sits between the arbiter
    // and the controller, whose "ready" depends on whether the request is for
    // the row it has open, and would otherwise reach back through the arbiter
    // to every user within the clock. Both pass a word per clock, so the
    // display and the self-test still get the controller's full speed.
    //
    // While a self-test runs, the PC's accesses are held back altogether, so
    // that it cannot change memory between the test's two passes. They are
    // held on both sides of the pipeline register: the bus access waits, and
    // a write that the PC finished just before starting the test, if it is
    // still in the register, is written after the test rather than during it.
    logic        mem_req_valid, mem_req_ready, mem_req_write, mem_rsp_valid;
    logic [23:0] mem_req_addr;
    logic [15:0] mem_req_wdata;

    logic        bist_busy, bist_req_valid, bist_req_ready, bist_req_write, bist_rsp_valid;
    logic [23:0] bist_req_addr;
    logic [15:0] bist_req_wdata;

    logic        fb_req_valid, fb_req_ready, fb_rsp_valid;
    logic [23:0] fb_req_addr;

    logic        pc_req_valid, pc_req_ready, pc_req_write;
    logic [23:0] pc_req_addr;
    logic [15:0] pc_req_wdata;
    logic        mem_pipe_ready;

    logic        sel_req_valid, sel_req_ready, sel_req_write, sel_req_same;
    logic [23:0] sel_req_addr;
    logic [15:0] sel_req_wdata;

    logic        req_valid, req_ready, req_write, req_same, rsp_valid, init_done;
    logic [23:0] req_addr;
    logic [15:0] req_wdata, rsp_rdata, user_rdata;

    logic        pvr_req_valid, pvr_req_ready, pvr_req_write, pvr_rsp_valid;
    logic [23:0] pvr_req_addr;
    logic [15:0] pvr_req_wdata;
    logic        tex_req_valid, tex_req_ready, tex_rsp_valid;
    logic [23:0] tex_req_addr;

    logic        fl_req_valid, fl_req_ready;
    logic [23:0] fl_req_addr;
    logic [15:0] fl_req_wdata;

    logic        start_busy, start_req_valid, start_req_ready;
    logic [23:0] start_req_addr;
    logic [15:0] start_req_wdata;

    /* verilator lint_off UNUSEDSIGNAL */
    logic [6:0]  arb_ready, arb_rsp_valid;     // (the flush and the start screen only write: no answers)
    /* verilator lint_on UNUSEDSIGNAL */
    assign fb_req_ready   = arb_ready[0];
    assign pvr_req_ready  = arb_ready[1];
    assign tex_req_ready  = arb_ready[2];
    assign fl_req_ready   = arb_ready[3];
    assign start_req_ready = arb_ready[4];
    assign bist_req_ready = arb_ready[5];
    assign pc_req_ready   = arb_ready[6];
    assign fb_rsp_valid   = arb_rsp_valid[0];
    assign pvr_rsp_valid  = arb_rsp_valid[1];
    assign tex_rsp_valid  = arb_rsp_valid[2];
    assign bist_rsp_valid = arb_rsp_valid[5];
    assign mem_rsp_valid  = arb_rsp_valid[6];

    wire pc_hold = bist_busy;
    assign mem_req_ready = mem_pipe_ready && !pc_hold;

    pipe_reg #(.WIDTH(1 + 24 + 16), .REGISTER_READY(1'b1)) u_pc_pipe (
        .clk      (clk),
        .rst      (rst),
        .in_data  ({mem_req_write, mem_req_addr, mem_req_wdata}),
        .in_valid (mem_req_valid && !pc_hold),
        .in_ready (mem_pipe_ready),
        .out_data ({pc_req_write, pc_req_addr, pc_req_wdata}),
        .out_valid(pc_req_valid),
        .out_ready(pc_req_ready)
    );

    mem_arbiter #(.PORTS(7), .AW(24)) u_arbiter (
        .clk         (clk),
        .rst         (rst),
        .req_valid   ({pc_req_valid && !bist_busy, bist_req_valid, start_req_valid, fl_req_valid, tex_req_valid, pvr_req_valid, fb_req_valid}),
        .req_ready   (arb_ready),
        .req_write   ({pc_req_write, bist_req_write, 1'b1, 1'b1, 1'b0, pvr_req_write, 1'b0}),
        .req_addr    ({pc_req_addr, bist_req_addr, start_req_addr, fl_req_addr, tex_req_addr, pvr_req_addr, fb_req_addr}),
        .req_wdata   ({pc_req_wdata, bist_req_wdata, start_req_wdata, fl_req_wdata, 16'h0000, pvr_req_wdata, 16'h0000}),
        .rsp_valid   (arb_rsp_valid),
        .rsp_rdata   (user_rdata),
        .out_valid   (sel_req_valid),
        .out_ready   (sel_req_ready),
        .out_write   (sel_req_write),
        .out_addr    (sel_req_addr),
        .out_wdata   (sel_req_wdata),
        .in_rsp_valid(rsp_valid),
        .in_rsp_rdata(rsp_rdata)
    );

    // "The same row as the request before" is worked out here, where the
    // requests enter the stage, and goes through it with them.
    mem_same_row u_same_row (
        .clk  (clk),
        .valid(sel_req_valid),
        .ready(sel_req_ready),
        .row  (sel_req_addr[23:9]),
        .same (sel_req_same)
    );

    pipe_reg #(.WIDTH(1 + 1 + 24 + 16), .REGISTER_READY(1'b1)) u_req_pipe (
        .clk      (clk),
        .rst      (rst),
        .in_data  ({sel_req_same, sel_req_write, sel_req_addr, sel_req_wdata}),
        .in_valid (sel_req_valid),
        .in_ready (sel_req_ready),
        .out_data ({req_same, req_write, req_addr, req_wdata}),
        .out_valid(req_valid),
        .out_ready(req_ready)
    );

    mem_regs u_mem_regs (
        .clk      (clk),
        .rst      (rst),
        .bus_valid(tgt_valid && sel_mem),
        .bus_write(tgt_write),
        .bus_addr (tgt_addr[7:0]),
        .bus_wdata(tgt_wdata),
        .bus_ready(mem_ready),
        .bus_rdata(mem_rdata),
        .req_valid(mem_req_valid),
        .req_ready(mem_req_ready),
        .req_write(mem_req_write),
        .req_addr (mem_req_addr),
        .req_wdata(mem_req_wdata),
        .rsp_valid(mem_rsp_valid),
        .rsp_rdata(user_rdata),
        .init_done(init_done)
    );

    mem_bist #(.AW(24)) u_mem_bist (
        .clk      (clk),
        .rst      (rst),
        .bus_valid(tgt_valid && sel_bist),
        .bus_write(tgt_write),
        .bus_addr (tgt_addr[7:0]),
        .bus_wdata(tgt_wdata),
        .bus_ready(bist_ready),
        .bus_rdata(bist_rdata),
        .busy     (bist_busy),
        .req_valid(bist_req_valid),
        .req_ready(bist_req_ready),
        .req_write(bist_req_write),
        .req_addr (bist_req_addr),
        .req_wdata(bist_req_wdata),
        .rsp_valid(bist_rsp_valid),
        .rsp_rdata(user_rdata)
    );

    // The start screen: a picture in a framebuffer, written once after a reset. It has the last 2^19 words of the memory, which programs come to last:
    // textures begin at word 0, framebuffers at 0x080000 (sw/host/hostlink.py, liveboard.py). So the picture stays until a program moves FB_BASE.
    // (A self-test over all of the memory that began in the first 8 ms after a reset would find the picture's words in place of its own.)
    localparam logic [23:0] START_BASE = 24'hF80000;
    if (START_SCREEN) begin : g_start
        if (H_ACTIVE != 640 || V_ACTIVE != 480 || FB_STRIDE != 1024) begin : g_check
            $error("pvr_core: the start screen is 640x480 pixels with 1024 words a line");
        end
        start_screen #(.AW(24), .BASE(START_BASE)) u_start_screen (
            .clk, .rst, .busy(start_busy),
            .req_valid(start_req_valid), .req_ready(start_req_ready), .req_addr(start_req_addr), .req_wdata(start_req_wdata)
        );
    end else begin : g_no_start
        assign {start_busy, start_req_valid, start_req_addr, start_req_wdata} = '0;
        wire _unused_start = &{1'b0, start_req_ready};
    end

    // The controller's own reset, a clock after the others'. The reset is one register with a thousand
    // users all over the chip, and at the controller logic follows it, next to the pins; so that way gets a
    // clock of its own. At the reset's end the controller is still in it when the others start, and then waits
    // for the memory to start. At its beginning the controller may take one more request, whose answer goes to
    // nobody: the arbiter has forgotten who asked. High from configuration on, as `rst` is: the controller's
    // first clock must be one of reset.
    always_ff @(posedge clk) rst_mem <= rst;

    sdram_ctrl #(
        .CLK_HZ     (CLK_HZ),
        .CAS_LATENCY(SDRAM_CAS_LATENCY),
        .READ_DELAY (SDRAM_READ_DELAY)
    ) u_sdram (
        .clk         (clk),
        .rst         (rst_mem),
        .req_valid   (req_valid),
        .req_ready   (req_ready),
        .req_write   (req_write),
        .req_addr    (req_addr),
        .req_same    (req_same),
        .req_wdata   (req_wdata),
        .rsp_valid   (rsp_valid),
        .rsp_rdata   (rsp_rdata),
        .init_done   (init_done),
        .sdram_csn   (sdram_csn),
        .sdram_rasn  (sdram_rasn),
        .sdram_casn  (sdram_casn),
        .sdram_wen   (sdram_wen),
        .sdram_ba    (sdram_ba),
        .sdram_a     (sdram_a),
        .sdram_dqm   (sdram_dqm),
        .sdram_dq_out(sdram_dq_out),
        .sdram_dq_oe (sdram_dq_oe),
        .sdram_dq_in (sdram_dq_in)
    );

    // ---- the tile renderer -------------------------------------------------------
    /* verilator lint_off PINCONNECTEMPTY */
    tile_render #(.AW(24), .STRIDE_BITS($clog2(FB_STRIDE))) u_render (
        .clk          (clk),
        .rst          (rst),
        .bus_valid    (tgt_valid && sel_pvr),
        .bus_write    (tgt_write),
        .bus_addr     (tgt_addr[7:0]),
        .bus_wdata    (tgt_wdata),
        .bus_ready    (pvr_ready),
        .bus_rdata    (pvr_rdata),
        .busy         (),
        .req_valid    (pvr_req_valid),
        .req_ready    (pvr_req_ready),
        .req_write    (pvr_req_write),
        .req_addr     (pvr_req_addr),
        .req_wdata    (pvr_req_wdata),
        .rsp_valid    (pvr_rsp_valid),
        .rsp_rdata    (user_rdata),
        .tex_req_valid(tex_req_valid),
        .tex_req_ready(tex_req_ready),
        .tex_req_addr (tex_req_addr),
        .tex_rsp_valid(tex_rsp_valid),
        .tex_rsp_rdata(user_rdata),
        .fl_req_valid (fl_req_valid),
        .fl_req_ready (fl_req_ready),
        .fl_req_addr  (fl_req_addr),
        .fl_req_wdata (fl_req_wdata)
    );
    /* verilator lint_on PINCONNECTEMPTY */

    // ---- video: timing, test pattern, framebuffer -----------------------------
    logic        fb_show, fb_shown, fb_overrun;
    logic [23:0] fb_base;

    fb_regs #(
        .WIDTH(H_ACTIVE), .HEIGHT(V_ACTIVE), .STRIDE(FB_STRIDE), .AW(24),
        .SHOW_AT_START(START_SCREEN), .BASE_AT_START(START_SCREEN ? START_BASE : 24'd0)
    ) u_fb_regs (
        .clk      (clk),
        .rst      (rst),
        .bus_valid(tgt_valid && sel_fb),
        .bus_write(tgt_write),
        .bus_addr (tgt_addr[7:0]),
        .bus_wdata(tgt_wdata),
        .bus_ready(fb_ready),
        .bus_rdata(fb_rdata),
        .show     (fb_show),
        .base     (fb_base),
        .overrun  (fb_overrun)
    );

    // Not before the start screen is there: the first lines would be asked for before the SDRAM has started, and count as late.
    // (From a register, as it goes to the pixel clock.)
    always_ff @(posedge clk) fb_shown <= fb_show && !start_busy && !rst;

    logic [XW-1:0] x;
    logic [YW-1:0] y;
    logic          de, hsync, vsync;
    logic [7:0]    pattern_r, pattern_g, pattern_b;

    video_timing #(
        .H_ACTIVE(H_ACTIVE), .H_FP(H_FP), .H_SYNC(H_SYNC), .H_BP(H_BP),
        .V_ACTIVE(V_ACTIVE), .V_FP(V_FP), .V_SYNC(V_SYNC), .V_BP(V_BP)
    ) u_timing (
        .clk(clk_pix), .rst(rst_pix), .x(x), .y(y), .de(de), .hsync(hsync), .vsync(vsync)
    );

    test_pattern #(.H_ACTIVE(H_ACTIVE), .V_ACTIVE(V_ACTIVE), .XW(XW), .YW(YW)) u_pattern (
        .x(x), .y(y), .de(de), .r(pattern_r), .g(pattern_g), .b(pattern_b)
    );

    fb_scanout #(
        .H_ACTIVE(H_ACTIVE), .V_ACTIVE(V_ACTIVE), .V_TOTAL(V_TOTAL), .STRIDE(FB_STRIDE),
        .XW(XW), .YW(YW), .AW(24)
    ) u_scanout (
        .clk_sys  (clk),
        .rst_sys  (rst),
        .show     (fb_shown),
        .base     (fb_base),
        .overrun  (fb_overrun),
        .req_valid(fb_req_valid),
        .req_ready(fb_req_ready),
        .req_addr (fb_req_addr),
        .rsp_valid(fb_rsp_valid),
        .rsp_rdata(user_rdata),
        .clk_pix  (clk_pix),
        .rst_pix  (rst_pix),
        .x        (x),
        .y        (y),
        .de       (de),
        .hsync    (hsync),
        .vsync    (vsync),
        .alt_r    (pattern_r),
        .alt_g    (pattern_g),
        .alt_b    (pattern_b),
        .r        (video_r),
        .g        (video_g),
        .b        (video_b),
        .de_out   (video_de),
        .hsync_out(video_hsync),
        .vsync_out(video_vsync)
    );
endmodule
