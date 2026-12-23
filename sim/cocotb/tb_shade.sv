// Test bench for rtl/shade/shade_pipe.sv: the pipeline with its texture
// cache, as they stand in Pass 2B, and the dithering that in the renderer comes
// after the tile (rtl/shade/dither.sv): the recorded cases are of 16-bit
// colours. The cache's memory side is the test's.
module tb_shade #(
    parameter int unsigned AW   = 24,
    parameter int unsigned IW   = 12,
    parameter int unsigned SETS = 5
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
    input  logic [3:0]      in_level,
    input  logic [3:0]      in_frac,
    input  logic            in_texture,
    input  logic            in_filter,
    input  logic            in_fog,
    input  logic            in_dither,
    input  logic [AW-1:0]   in_tex_base,
    input  logic [3:0]      in_tex_nu,
    input  logic [3:0]      in_tex_nv,
    input  logic [3:0]      in_wrap,
    input  logic [1:0]      in_fade,
    input  logic [7:0]      in_alpha,
    input  logic [9:0]      in_vertex_alpha,
    input  logic            in_no_vtx,
    input  logic            in_no_tex,
    input  logic [2:0]      in_combine,
    input  logic            in_color_last,
    input  logic            in_textured,
    input  logic [1:0]      in_tex_format,
    input  logic            in_two,
    input  logic [31:0]     in_sb,
    input  logic [31:0]     in_tb,
    input  logic [3:0]      in_levelb,
    input  logic            in_filterb,
    input  logic [AW-1:0]   in_tex_baseb,
    input  logic [3:0]      in_tex_nub,
    input  logic [3:0]      in_tex_nvb,
    input  logic [3:0]      in_wrapb,
    input  logic [1:0]      in_tex_formatb,
    input  logic            in_pair,
    input  logic            in_first,
    input  logic            in_second,
    input  logic [2:0]      in_over,
    input  logic [7:0]      in_over_alpha,
    input  logic            in_over_no_vtx,
    input  logic            in_over_no_tex,
    output logic            out_valid,
    output logic [IW-1:0]   out_id,
    output logic [15:0]     out_color,
    output logic [7:0]      out_alpha,      // a clock before out_color, as out_rgb is
    output logic [23:0]     out_rgb,        // a clock before out_color, for a pixel in the clock before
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
    logic [7:0]               lk_need;
    logic [7:0][AW-BLOCK-1:0] lk_block;
    logic [7:0][BLOCK-3:0]    lk_word;
    logic [7:0][15:0]         lk_data;

    // What dithering needs goes along in the pixel's number.
    logic          pipe_valid;
    logic [IW+4:0] pipe_id;

    shade_pipe #(.AW(AW), .IW(IW + 5), .BLOCK(BLOCK)) u_pipe (
        .in_id({in_dither, in_y, in_x, in_id}), .out_valid(pipe_valid), .out_id(pipe_id), .*);

    dither u_dither (.clk, .en(1'b1), .rgb(out_rgb), .x(pipe_id[IW +: 2]), .y(pipe_id[IW + 2 +: 2]), .on(pipe_id[IW + 4]),
                     .color(out_color));
    always_ff @(posedge clk) begin
        out_valid <= pipe_valid && !rst;
        out_id    <= pipe_id[IW-1:0];
    end

    /* verilator lint_off PINCONNECTEMPTY */
    rast_cache #(.AW(AW), .BLOCK(BLOCK), .SETS(SETS)) u_cache (
        .clk, .rst, .flush(1'b0), .busy(cache_busy), .fetches, .fetched(),
        .lk_valid, .lk_need, .lk_block, .lk_word, .lk_hit, .lk_data, .lk_miss,
        .req_valid, .req_ready, .req_addr, .rsp_valid, .rsp_rdata
    );
    /* verilator lint_on PINCONNECTEMPTY */
endmodule
