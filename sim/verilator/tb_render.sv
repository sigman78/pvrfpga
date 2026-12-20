// Simulation top for sim/verilator/tb_render.cpp: the tile renderer
// (rtl/tile/tile_render.sv) on the memory as the board has it: arbiter,
// SDRAM controller, pin registers and the strict SDRAM model, as in
// rtl/pvr_core.sv and sim/cocotb/tb_core.sv. The registers are driven
// directly; the test reads and writes the model's memory from outside.
module tb_render #(
    parameter int unsigned CLK_HZ      = 100_000_000,
    parameter int unsigned CAS_LATENCY = 2
) (
    input  logic        clk,
    input  logic        rst,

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

    tile_render u_render (
        .clk, .rst, .bus_valid, .bus_write, .bus_addr, .bus_wdata, .bus_ready, .bus_rdata, .busy,
        .req_valid(r_valid), .req_ready(r_ready), .req_write(r_write), .req_addr(r_addr), .req_wdata(r_wdata),
        .rsp_valid(r_rsp), .rsp_rdata(user_rdata),
        .tex_req_valid(t_valid), .tex_req_ready(t_ready), .tex_req_addr(t_addr),
        .tex_rsp_valid(t_rsp), .tex_rsp_rdata(user_rdata)
    );

    logic        sel_valid, sel_ready, sel_write, sel_same;
    logic [23:0] sel_addr;
    logic [15:0] sel_wdata;
    logic        req_valid, req_ready, req_write, req_same, rsp_valid;
    logic [23:0] req_addr;
    logic [15:0] req_wdata, rsp_rdata;

    mem_arbiter #(.PORTS(2), .AW(24)) u_arbiter (
        .clk, .rst,
        .req_valid   ({t_valid, r_valid}),
        .req_ready   ({t_ready, r_ready}),
        .req_write   ({1'b0, r_write}),
        .req_addr    ({t_addr, r_addr}),
        .req_wdata   ({16'h0000, r_wdata}),
        .rsp_valid   ({t_rsp, r_rsp}),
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
