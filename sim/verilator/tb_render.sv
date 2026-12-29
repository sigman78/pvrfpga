// Simulation top for sim/verilator/tb_render.cpp: the tile renderer
// (rtl/tile/tile_render.sv) on the memory as the board has it: arbiter,
// SDRAM controller, pin registers and the strict SDRAM model, as in
// rtl/pvr_core.sv and sim/cocotb/tb_core.sv. The registers are driven
// directly; the test reads and writes the model's memory from outside.
//
// `load` puts another reader on the arbiter's first port, as the display is
// on the board: every 2,667 clocks (a display line at 83.33 MHz) it reads a
// run of words from a part of the memory nobody else uses. 0: none; 1: 640
// words, the display; 2: 2,000 words, three quarters of all the memory's time.
//
// `up_words` is an upload over the FT232H while the frame is drawn (hostlink.py live): so many words from the PC on the arbiter's last port, as
// rtl/mem/mem_regs.sv gives them. The link brings one every 12 clocks (14.8 MB/s) and holds up to 1,024. Each is a request of
// its own, 7 clocks after the one before at the earliest. From `up_start` on.
module tb_render #(
    parameter int unsigned CLK_HZ      = 100_000_000,
    parameter int unsigned CAS_LATENCY = 2
) (
    input  logic        clk,
    input  logic        rst,
    input  logic [1:0]  load,
    input  logic        up_start,
    input  logic [16:0] up_words,
    output logic [16:0] up_left,

    input  logic        bus_valid,
    input  logic        bus_write,
    input  logic [7:0]  bus_addr,
    input  logic [31:0] bus_wdata,
    output logic        bus_ready,
    output logic [31:0] bus_rdata,
    output logic        busy,
    output logic        init_done,
    output int unsigned model_errors
);
    logic        r_valid, r_ready, r_write, r_rsp;
    logic [23:0] r_addr;
    logic [15:0] r_wdata;
    logic        t_valid, t_ready, t_rsp;
    logic [23:0] t_addr;
    logic [15:0] user_rdata;
    logic        f_valid, f_ready;
    logic [23:0] f_addr;
    logic [15:0] f_wdata;
    /* verilator lint_off UNUSEDSIGNAL */
    logic        f_rsp, l_rsp, u_rsp;
    /* verilator lint_on UNUSEDSIGNAL */

    logic        l_valid, l_ready;
    logic [23:0] l_addr;
    logic [11:0] l_clock, l_left;
    always_ff @(posedge clk) begin
        l_clock <= (l_clock == 12'd2666) ? 12'd0 : l_clock + 12'd1;
        if (l_valid && l_ready) begin
            l_addr <= l_addr + 24'd1;
            l_left <= l_left - 12'd1;
            if (l_left == 12'd1) l_valid <= 1'b0;
        end
        if (l_clock == 12'd0 && load != 2'd0 && !l_valid) begin
            l_valid <= 1'b1;
            l_left  <= (load == 2'd1) ? 12'd640 : 12'd2000;
            l_addr  <= {4'hE, l_addr[19:10] + 10'd1, 10'd0};
        end
        if (rst) begin
            l_valid <= 1'b0;
            l_clock <= 12'd0;
            l_addr  <= 24'hE00000;
        end
    end

    // The upload.
    logic        u_valid, u_ready;
    logic [23:0] u_addr;
    logic [3:0]  u_beat;
    logic [16:0] u_coming;                // not yet over the link
    logic [10:0] u_here;                  // over it, and not yet in the memory
    logic [2:0]  u_pause;
    wire         u_comes = (u_beat == 4'd11) && u_coming != '0 && u_here < 11'd1024;
    wire         u_goes  = u_valid && u_ready;
    assign u_valid = (u_here != '0) && (u_pause == '0);
    assign up_left = u_coming + 17'(u_here);
    always_ff @(posedge clk) begin
        u_beat <= (u_beat == 4'd11) ? 4'd0 : u_beat + 4'd1;
        if (u_comes) u_coming <= u_coming - 17'd1;
        u_here <= u_here + 11'(u_comes) - 11'(u_goes);
        if (u_goes) begin
            u_addr  <= u_addr + 24'd1;
            u_pause <= 3'd6;
        end else if (u_pause != '0) u_pause <= u_pause - 3'd1;
        if (up_start) u_coming <= up_words;
        if (rst) begin
            u_coming <= '0;
            u_here   <= '0;
            u_pause  <= '0;
            u_beat   <= '0;
            u_addr   <= 24'hD00000;
        end
    end

    tile_render u_render (
        .clk, .rst, .bus_valid, .bus_write, .bus_addr, .bus_wdata, .bus_ready, .bus_rdata, .busy,
        .req_valid(r_valid), .req_ready(r_ready), .req_write(r_write), .req_addr(r_addr), .req_wdata(r_wdata),
        .rsp_valid(r_rsp), .rsp_rdata(user_rdata),
        .tex_req_valid(t_valid), .tex_req_ready(t_ready), .tex_req_addr(t_addr),
        .tex_rsp_valid(t_rsp), .tex_rsp_rdata(user_rdata),
        .fl_req_valid(f_valid), .fl_req_ready(f_ready), .fl_req_addr(f_addr), .fl_req_wdata(f_wdata)
    );

    logic        sel_valid, sel_ready, sel_write, sel_same;
    logic [23:0] sel_addr;
    logic [15:0] sel_wdata;
    logic        req_valid, req_ready, req_write, req_same, rsp_valid;
    logic [23:0] req_addr;
    logic [15:0] req_wdata, rsp_rdata;

    mem_arbiter #(.PORTS(5), .AW(24)) u_arbiter (
        .clk, .rst,
        .req_valid   ({u_valid, f_valid, t_valid, r_valid, l_valid}),
        .req_ready   ({u_ready, f_ready, t_ready, r_ready, l_ready}),
        .req_write   ({1'b1, 1'b1, 1'b0, r_write, 1'b0}),
        .req_addr    ({u_addr, f_addr, t_addr, r_addr, l_addr}),
        .req_wdata   ({u_addr[15:0], f_wdata, 16'h0000, r_wdata, 16'h0000}),
        .rsp_valid   ({u_rsp, f_rsp, t_rsp, r_rsp, l_rsp}),
        .rsp_rdata   (user_rdata),
        .out_valid   (sel_valid),
        .out_ready   (sel_ready),
        .out_write   (sel_write),
        .out_addr    (sel_addr),
        .out_wdata   (sel_wdata),
        .in_rsp_valid(rsp_valid),
        .in_rsp_rdata(rsp_rdata)
    );

    mem_same_row u_same_row (
        .clk, .valid(sel_valid), .ready(sel_ready), .row(sel_addr[23:9]), .same(sel_same)
    );

    pipe_reg #(.WIDTH(1 + 1 + 24 + 16), .REGISTER_READY(1'b1)) u_req_pipe (
        .clk, .rst,
        .in_data  ({sel_same, sel_write, sel_addr, sel_wdata}),
        .in_valid (sel_valid),
        .in_ready (sel_ready),
        .out_data ({req_same, req_write, req_addr, req_wdata}),
        .out_valid(req_valid),
        .out_ready(req_ready)
    );

    logic        sdram_csn, sdram_rasn, sdram_casn, sdram_wen;
    logic [1:0]  sdram_ba, sdram_dqm;
    logic [12:0] sdram_a;
    logic [15:0] sdram_dq_out, sdram_dq_in;
    logic        sdram_dq_oe;

    sdram_ctrl #(.CLK_HZ(CLK_HZ), .CAS_LATENCY(CAS_LATENCY), .READ_DELAY(CAS_LATENCY + 3)) u_ctrl (
        .clk, .rst, .req_valid, .req_ready, .req_write, .req_addr, .req_same, .req_wdata, .rsp_valid, .rsp_rdata,
        .init_done, .sdram_csn, .sdram_rasn, .sdram_casn, .sdram_wen, .sdram_ba, .sdram_a, .sdram_dqm,
        .sdram_dq_out, .sdram_dq_oe, .sdram_dq_in
    );

    // ---- the pin registers, as in sdram_pads.sv -------------------------------
    /* verilator lint_off PROCASSINIT */
    logic [3:0]  cmd_q = 4'b0111, cmd_pad = 4'b0111;
    /* verilator lint_on PROCASSINIT */
    logic [1:0]  ba_q, ba_pad, dqm_q, dqm_pad;
    logic [12:0] a_q, a_pad;
    logic [15:0] dq_out_q, dq_out_pad, dq_pin;
    logic        oe_q, oe_pad;

    always_ff @(posedge clk) begin
        cmd_q    <= {sdram_csn, sdram_rasn, sdram_casn, sdram_wen};
        ba_q     <= sdram_ba;
        a_q      <= sdram_a;
        dqm_q    <= sdram_dqm;
        dq_out_q <= sdram_dq_out;
        oe_q     <= sdram_dq_oe;

        cmd_pad    <= cmd_q;
        ba_pad     <= ba_q;
        a_pad      <= a_q;
        dqm_pad    <= dqm_q;
        dq_out_pad <= dq_out_q;
        oe_pad     <= sdram_dq_oe || oe_q;

        sdram_dq_in <= dq_pin;
    end

    /* verilator lint_off PINCONNECTEMPTY */
    sdram_model #(.REF_WINDOW(32), .T_REF_NS(250_000.0)) u_sdram (
        .clk      (~clk),
        .power_off(rst),
        .cke      (1'b1),
        .csn      (cmd_pad[3]),
        .rasn     (cmd_pad[2]),
        .casn     (cmd_pad[1]),
        .wen      (cmd_pad[0]),
        .ba       (ba_pad),
        .a        (a_pad),
        .dqm      (dqm_pad),
        .dq_i     (dq_out_pad),
        .dq_i_oe  (oe_pad),
        .dq_o     (dq_pin),
        .dq_o_oe  (),
        .errors   (model_errors)
    );
    /* verilator lint_on PINCONNECTEMPTY */
endmodule
