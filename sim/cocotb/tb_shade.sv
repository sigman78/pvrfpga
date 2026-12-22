// Test bench for rtl/shade/shade_pipe.sv: the pipeline with its texture
// cache, as they stand in Pass 2B. The cache's memory side is the test's.
module tb_shade #(
    parameter int unsigned AW   = 24,
    parameter int unsigned IW   = 12,
    parameter int unsigned SETS = 6
) (
    input  logic            clk,
    input  logic            rst,
    input  logic [15:0]     fog_color,
    input  logic            fog_we,
    input  logic [5:0]      fog_at,
    input  logic [7:0]      fog_value,
    input  logic            in_valid,
    output logic            in_ready,
    input  logic [IW-1:0]   in_id,
    input  logic [1:0]      in_x,
    input  logic [1:0]      in_y,
    input  logic [15:0]     in_depth,
    input  logic [29:0]     in_rgb,
    input  logic [31:0]     in_s,
    input  logic [31:0]     in_t,
    input  logic [31:0]     in_q,
    input  logic [15:0]     in_lod,
    input  logic            in_texture,
    input  logic            in_filter,
    input  logic            in_mip,
    input  logic            in_trilinear,
    input  logic            in_fog,
    input  logic            in_dither,
    input  logic [AW-1:0]   in_tex_base,
    input  logic [3:0]      in_tex_nu,
    input  logic [3:0]      in_tex_nv,
    input  logic            in_tex_levels,
    input  logic [3:0]      in_wrap,
    output logic            out_valid,
    output logic [IW-1:0]   out_id,
    output logic [15:0]     out_color,
    output logic            busy,
    output logic [31:0]     fetches,
    output logic            req_valid,
    input  logic            req_ready,
    output logic [AW-1:0]   req_addr,
    input  logic            rsp_valid,
    input  logic [15:0]     rsp_rdata
);
    localparam int unsigned BLOCK = 6;

    logic                     lk_valid, lk_hit, lk_miss, cache_busy;
    logic [3:0]               lk_need;
    logic [3:0][AW-BLOCK-1:0] lk_block;
    logic [3:0][BLOCK-3:0]    lk_word;
    logic [3:0][15:0]         lk_data;

    shade_pipe #(.AW(AW), .IW(IW), .BLOCK(BLOCK)) u_pipe (.in_trilinear_only(1'b0), .*);

    /* verilator lint_off PINCONNECTEMPTY */
    rast_cache #(.AW(AW), .BLOCK(BLOCK), .SETS(SETS)) u_cache (
        .clk, .rst, .flush(1'b0), .busy(cache_busy), .fetches, .fetched(),
        .lk_valid, .lk_need, .lk_block, .lk_word, .lk_hit, .lk_data, .lk_miss,
        .req_valid, .req_ready, .req_addr, .rsp_valid, .rsp_rdata
    );
    /* verilator lint_on PINCONNECTEMPTY */
endmodule
