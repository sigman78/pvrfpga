// Pass 2B's pixel pipeline: a pixel's colour from what its triangle says
// about it.
//
// What comes out is defined by sim/ref_model/pipeline.cpp, shade_colour(),
// and that is the Voodoo-class project's arithmetic (sim/ref_model/pixel.hpp).
// So is this: the stages below are that project's rast_engine.sv from the
// division to the fog, with its units as they are (rast_persp,
// rast_fog, rast_queue, and rast_cache beside this module). What is different
// here:
//
//   - The modes and the texture belong to the pixel, not to registers: in a
//     deferred renderer neighbouring pixels are of different triangles. They
//     travel with the pixel as far as they are needed.
//   - No depth test and no memory address: the pixel is known to be visible, and
//     goes to its position in the tile (`id`, passed through).
//   - A texel is a colour of 16 bits, or has an alpha (`in_tex_format`), which
//     goes through the filters as a fourth channel and is then multiplied by
//     the material's and the vertices'. Fog does nothing to it.
//   - A colour channel comes in as its plane has it, linear or in perspective (rast_persp_color), and is clamped to
//     0..255 here (format.hpp, Record::channel).
//   - The colour comes out with its 8 bits a channel. Dithering and the 16
//     bits come after blending (rtl/tile/tile_blend.sv, rtl/shade/dither.sv).
//   - Nothing waits at the end: who takes the pixels always can. So the
//     count of pixels on their way only guards the queue.
//
// Stages (a pixel is in each for one clock; the numbers are the sibling's):
//
//   0       taken. S, T and Q go into the division
//   1..19   ... rast_persp, 20 clocks, and beside it rast_persp_color, 22; the rest waits in two delay lines
//   20      u and v, less half a texel if filtered; the level's size
//   21      whole part and fraction; beyond the level's sides: which texel is
//           seen there, and where its neighbour is (`place`). Into the queue
//   22..23  ... rast_queue
//   24      out of the queue
//   25      the four texels' addresses in the level; where the level begins
//   26, 27  the materials' alphas times the vertices'
//   26      the cache is asked
//   27..28  ... rast_cache, three clocks
//   29      the texels are there, or the cache has to fetch: then this pixel
//           and those behind it up to the queue are dropped from the stages
//           and the queue gives them again
//   30      the four in order
//   31..34  ... rast_bilinear, one for each level
//   35, 36  trilinear: the two levels' colours blended
//   37      the two textures' colours side by side
//   38      the alphas multiplied: the pixel's, and the weight of the second texture
//   39..41  the first texture combined with the vertex colour, or with the second texture (rast_over)
//   42..44  that with the other of the two
//   45      how far it is from the fog's colour; the amount of fog at its depth
//   46      the two multiplied
//   47      the colour moved that much towards the fog's: out
//
// (The sibling has one stage for each of the pairs here:
// at 100 MHz a difference, its multiplication and the addition after it do
// not fit into one clock. The registers' names below still carry the
// sibling's numbers.)
//
// Trilinear: a pixel of two MIP levels looks both up in one clock. There is one division: the next level's u and v are this
// level's, shifted right by one more. From there to the two bilinear filters each level has its own way ("b" in a name: the next level's), and
// the cache answers for all eight texels together. (Where the second level has no weight the pixel comes as one of a single level:
// rast_level.sv.) So a trilinear pixel takes one clock like any other.
//
// The pixels come out in the order in which they went in.
module shade_pipe #(
    parameter int unsigned AW    = 24,
    parameter int unsigned IW    = 10,          // bits of `id`
    parameter int unsigned TB    = 8,           // the largest texture is 2**TB texels a side
    parameter int unsigned BLOCK = 6,           // the texture cache's blocks are 2**BLOCK words
    parameter int unsigned DEPTH = 64           // pixels on their way at most; the queue's size
) (
    input  logic                 clk,
    input  logic                 rst,           // synchronous, active high

    // The frame's: these do not change while pixels are on their way.
    input  logic [15:0]          fog_color,
    input  logic                 fog_we,        // one clock: an entry of the fog table
    input  logic [5:0]           fog_at,
    input  logic [7:0]           fog_value,

    // A pixel. It is taken in the clock in which in_valid and in_ready are
    // both high; everything else must hold until then.
    input  logic                 in_valid,
    output logic                 in_ready,
    input  logic [IW-1:0]        in_id,
    input  logic [15:0]          in_depth,
    input  logic [3:0][31:0]     in_color,      // blue, green, red, the vertices' alpha (highest): each linear, 16.16,
    input  logic [1:0]           in_persp,      //   or times 1 / w: [0] the colour, [1] the alpha
    input  logic [7:0]           in_alpha,      // the material's alpha,
    input  logic                 in_no_vtx,     //   times the vertices' unless this is set,
    input  logic                 in_no_tex,     //   times the texel's unless this is
    input  logic [2:0]           in_combine,    // the colour combine mode: 0 modulate, 1 modulate 2x, 2 add, 3 add signed, 4 decal, 5 the texture alone
    input  logic                 in_color_last, // with two textures: they are combined first, then comes the vertex colour
    input  logic                 in_textured,   // the pixel has a first texture (in_texture: its first lookup is one)
    input  logic [31:0]          in_s,
    input  logic [31:0]          in_t,
    input  logic [31:0]          in_q,
    input  logic [3:0]           in_level,      // the texture's MIP level it is drawn from
    input  logic                 in_texture,
    input  logic                 in_filter,
    input  logic                 in_fog,
    input  logic [1:0]           in_fade,       // what it fades to: 0 the fog's colour, 1 black, 2 white, 3 the grey 128
    /* verilator lint_off UNUSEDSIGNAL */
    input  logic [AW-1:0]        in_tex_base,   // a multiple of 2**BLOCK
    /* verilator lint_on UNUSEDSIGNAL */
    input  logic [3:0]           in_tex_nu,
    input  logic [3:0]           in_tex_nv,
    input  logic [3:0]           in_wrap,       // beyond the texture's sides, [1:0] across, [3:2] down:
                                                // 0 it repeats, 1 its edge goes on, 2 it is mirrored
    input  logic [1:0]           in_tex_format, // a texel's word: 0 RGB565, 1 ARGB1555, 2 ARGB4444

    // A second lookup in the same clock, with everything of its own but Q: the same texture's next MIP level, or the
    // pixel's second texture.
    input  logic                 in_two,        // there is one
    input  logic [3:0]           in_frac,       // the next level: how far it is to there, in sixteenths; 0 for a second texture
    input  logic [31:0]          in_sb,
    input  logic [31:0]          in_tb,
    input  logic [3:0]           in_levelb,
    input  logic                 in_filterb,
    /* verilator lint_off UNUSEDSIGNAL */
    input  logic [AW-1:0]        in_tex_baseb,
    /* verilator lint_on UNUSEDSIGNAL */
    input  logic [3:0]           in_tex_nub,
    input  logic [3:0]           in_tex_nvb,
    input  logic [3:0]           in_wrapb,
    input  logic [1:0]           in_tex_formatb,

    // The second texture's colour over the first's (rast_over.sv). A pixel with a texture of two levels comes twice, once for each texture.
    input  logic                 in_pair,       // the second lookup is the second texture
    input  logic                 in_first,      // the pixel's first of two visits: nothing comes out, the texture's colour is kept
    input  logic                 in_second,     // the second, next after it, with the second texture
    input  logic [2:0]           in_over,       // how
    input  logic [7:0]           in_over_alpha, // the second material's alpha: a weight, with factors like the pixel's
    input  logic                 in_over_no_vtx,
    input  logic                 in_over_no_tex,

    output logic                 out_valid,
    output logic [IW-1:0]        out_id,
    output logic [23:0]          out_rgb,       // red highest
    output logic [7:0]           out_alpha,
    output logic                 busy,          // pixels are on their way

    // To the texture cache (rast_cache.sv).
    output logic                      lk_valid,
    output logic [7:0]                lk_need,       // [3:0] the pixel's level, [7:4] the next
    output logic [7:0][AW-BLOCK-1:0]  lk_block,
    output logic [7:0][BLOCK-3:0]     lk_word,
    input  logic                      lk_hit,
    input  logic [7:0][15:0]          lk_data,
    input  logic                      lk_miss,
    input  logic                      cache_busy
);
    localparam int unsigned BKW = AW - BLOCK;

    // ---- taking a pixel ---------------------------------------------------------
    localparam int unsigned CW = $clog2(DEPTH + 1);
    logic [CW-1:0] on_the_way;
    logic          room;              // on_the_way != DEPTH, in a register of its own:
                                      // it goes a long way, to whoever sends the pixels

    wire  emit = in_valid && room;
    assign in_ready = room;

    // ---- the texture coordinates ------------------------------------------------
    localparam int unsigned DIV = 20;

    logic signed [17:0] u_div, v_div, ub_div, vb_div;
    logic [3:0]  level_div, levelb_div;
    logic [4:0]  n_div;
    logic [16:0] r_div;
    logic [3:0][7:0] color_21;

    rast_persp u_persp (
        .clk        (clk),
        .s          (in_s),
        .t          (in_t),
        .q          (in_q),
        .level_in   (in_level),
        .sb         (in_sb),
        .tb         (in_tb),
        .levelb_in  (in_levelb),
        .n          (n_div),
        .r          (r_div),
        .u          (u_div),
        .v          (v_div),
        .level      (level_div),
        .ub         (ub_div),
        .vb         (vb_div),
        .levelb     (levelb_div)
    );

    // It is there when the pixel goes into the queue.
    rast_persp_color u_persp_color (.clk, .on(in_persp), .c(in_color), .n(n_div), .r(r_div), .color(color_21));

    // ---- small sums (the sibling's) ---------------------------------------------
    function automatic logic [23:0] expand565(input logic [15:0] c);
        return {c[15:11], c[15:13], c[10:5], c[10:9], c[4:0], c[4:2]};
    endfunction

    function automatic logic signed [17:0] times(input logic signed [13:0] d, input logic [3:0] f);
        return (f[0] ? 18'(d)       : 18'sd0) + (f[1] ? 18'(d) <<< 1 : 18'sd0)
             + (f[2] ? 18'(d) <<< 2 : 18'sd0) + (f[3] ? 18'(d) <<< 3 : 18'sd0);
    endfunction

    /* verilator lint_off UNUSEDSIGNAL */
    // Two levels' channel: `gap` (the next level's less this one's) times f/16 added to this one's.
    function automatic logic [7:0] lerp_level(input logic [7:0] from, input logic signed [8:0] gap, input logic [3:0] f);
        logic signed [17:0] sum;
        sum = 18'({from, 4'd0}) + times(14'(gap), f);
        return sum[11:4];
    endfunction

    // Two alphas multiplied; `by1` is the one plus one (1..256).
    function automatic logic [7:0] both(input logic [7:0] a, input logic [8:0] by1);
        logic [16:0] product;
        product = {9'd0, a} * {8'd0, by1};
        return product[15:8];
    endfunction

    // A channel moved towards the fog's (the sibling's `towards`, in two
    // halves): `step` is the fog's channel less this one, `weight` (0..256) how
    // many 256ths of that way it goes.
    function automatic logic signed [10:0] share_of(input logic signed [8:0] step, input logic [8:0] weight);
        logic signed [18:0] share;
        share = step * $signed({1'b0, weight});
        return 11'(share >>> 8);
    endfunction

    function automatic logic [7:0] fog_blend(input logic [7:0] ch, input logic signed [10:0] share);
        logic signed [10:0] sum;
        sum = $signed({3'b000, ch}) + share;
        return sum[7:0];
    endfunction
    /* verilator lint_on UNUSEDSIGNAL */

    // ---- the stages -------------------------------------------------------------
    localparam int unsigned QIN = DIV + 1;    // 21: the stage that goes into the queue
    localparam int unsigned QO  = DIV + 4;    // 24: out of the queue
    localparam int unsigned HIT = QO + 5;     // 29: the cache's answer
    localparam int unsigned MIX = HIT + 5;    // 34: has the texture's colour, from one level
    localparam int unsigned TEX = MIX + 2;    // 36: has it from both
    localparam int unsigned ALP = TEX + 2;    // 38: has its alphas
    localparam int unsigned ONE = ALP + 3;    // 41: the first two of its colours are combined
    localparam int unsigned OVR = ONE + 3;    // 44: all of them
    localparam int unsigned FOG = OVR + 1;    // 45: has the amount of fog
    localparam int unsigned OUT = FOG + 2;    // 47: is in the fog

    // What goes with the pixel all the way, as one word.
    typedef struct packed {
        logic [7:0]     vertex;   // the vertices' alpha: this and
        logic [23:0]    c;        //   their colour (red, green, blue) come to it at the queue
        logic [15:0]    z;        // depth, for the fog
        logic [IW-1:0]  id;
        logic [7:0]     alpha;    // the material's alpha; from stage 27 on with the vertices' if that counts
        logic           no_vtx, over_no_vtx, no_tex, over_no_tex;
        logic [2:0]     combine;
        logic           last;     // the vertices' colour comes last
        logic           textured;
        logic [1:0]     fade;
        logic           two;      // there is a second lookup
        logic [3:0]     frac;     // this far from the first lookup's colour to the second's; 0 unless they are two levels
        logic           pair, first, second;
        logic [2:0]     over;
        logic [7:0]     over_alpha;
        logic           texture;
        logic           filter;
        logic           fog;
        logic [1:0]     how;      // what a texel's word is
        logic [BKW-1:0] base;     // the texture's address, in blocks
        logic [3:0]     nu;
        logic [3:0]     nv;
        logic           filterb;  // the second lookup's
        logic [1:0]     howb;
        logic [BKW-1:0] baseb;
        logic [3:0]     nub;
        logic [3:0]     nvb;
    } along_t;

    localparam int unsigned WW = $bits(along_t) - 32;       // what waits: all but the colour
    along_t along_21;
    /* verilator lint_off UNUSEDSIGNAL */
    along_t along_in;
    /* verilator lint_on UNUSEDSIGNAL */
    logic [WW-1:0] along_wait;
    assign along_in = '{vertex: 8'd0, c: 24'd0, z: in_depth, id: in_id, alpha: in_alpha, no_vtx: in_no_vtx, over_no_vtx: in_over_no_vtx,
                        no_tex: in_no_tex, over_no_tex: in_over_no_tex, combine: in_combine,
                        last: in_color_last && in_textured && (in_pair || in_second), textured: in_textured,
                        fade: in_fade, two: in_two, frac: in_frac, pair: in_pair, first: in_first, second: in_second, over: in_over, over_alpha: in_over_alpha,
                        texture: in_texture, filter: in_filter, fog: in_fog, how: in_tex_format, base: in_tex_base[AW-1:BLOCK],
                        nu: in_tex_nu, nv: in_tex_nv, filterb: in_filterb, howb: in_tex_formatb, baseb: in_tex_baseb[AW-1:BLOCK],
                        nub: in_tex_nub, nvb: in_tex_nvb};

    delay_line #(.WIDTH(WW), .DELAY(QIN + 1)) u_wait (
        .clk, .in(along_in[WW-1:0]), .out(along_wait)
    );
    assign along_21 = {color_21, along_wait};

    // The factor of the materials' alphas that the vertices' is, plus one (stage 26).
    logic [8:0] by_26, over_by_26;

    // What the stages around the division's end need of it, two clocks earlier.
    logic [3:0] nu_19, nv_19, wrap_19, wrap_20;
    logic       filter_19, filter_20;
    logic [3:0] nub_19, nvb_19, wrapb_19, wrapb_20;
    logic       filterb_19, filterb_20;

    delay_line #(.WIDTH(26), .DELAY(QIN - 1)) u_early (
        .clk, .in({in_wrap, in_tex_nu, in_tex_nv, in_filter, in_wrapb, in_tex_nub, in_tex_nvb, in_filterb}),
        .out({wrap_19, nu_19, nv_19, filter_19, wrapb_19, nub_19, nvb_19, filterb_19})
    );

    logic           pv [0:QIN];        // there is a pixel in the stage

    logic signed [18:0] uq_20, vq_20;
    logic [3:0]     ku_20, kv_20;
    logic [TB:0]    wide_20, high_20;  // the level's size, 1 << ku and 1 << kv
    logic signed [18:0] uq_20b, vq_20b;     // the same for the second lookup
    logic [3:0]     ku_20b, kv_20b;
    logic [TB:0]    wide_20b, high_20b;

    // Which of a level's texels is seen in column (or row) `at` of the endless plane, and the way
    // from it to its neighbour in column `at` + 1 for the filter: one up, `less`: one down (in a
    // mirrored part), or `still`: the same one (at a side that goes on or is mirrored).
    typedef struct packed {
        logic          less;
        logic          still;
        logic [TB-1:0] texel;
    } place_t;
    /* verilator lint_off UNUSEDSIGNAL */
    function automatic place_t place(input logic signed [14:0] at, input logic [TB:0] size, input logic [1:0] wrap);
        logic [TB-1:0] last, low;
        logic          in_mirror, below0, beyond;
        place_t        p;
        last      = TB'(size - (TB + 1)'(1));
        low       = at[TB-1:0] & last;
        in_mirror = wrap[1] && |(at[TB:0] & size);          // every second copy
        below0    = wrap[0] && at[14];
        beyond    = wrap[0] && !at[14] && |(at[13:0] & ~14'(last));
        p.texel = below0 ? '0 : beyond ? last : in_mirror ? low ^ last : low;
        p.still = below0 || beyond || (wrap != 2'd0 && low == last);
        p.less  = in_mirror && low != last;
        return p;
    endfunction
    /* verilator lint_on UNUSEDSIGNAL */
    place_t         pu_21, pv_21, pu_24, pv_24;
    logic [3:0]     ku_21, kv_21;
    logic [3:0]     turns_21;
    logic [3:0]     fu_21, fv_21;
    place_t         pu_21b, pv_21b, pu_24b, pv_24b;
    logic [3:0]     ku_21b, kv_21b, turns_21b, fu_21b, fv_21b;

    wire [3:0]      ku_div = (nu_19 > level_div) ? nu_19 - level_div : 4'd0;
    wire [3:0]      kv_div = (nv_19 > level_div) ? nv_19 - level_div : 4'd0;

    wire [3:0]      ku_divb = (nub_19 > levelb_div) ? nub_19 - levelb_div : 4'd0;
    wire [3:0]      kv_divb = (nvb_19 > levelb_div) ? nvb_19 - levelb_div : 4'd0;

    // The queue, and what comes out of it.
    localparam int unsigned LW = 12 + 2 * $bits(place_t) + 8;       // of each lookup
    localparam int unsigned QW = $bits(along_t) + 2 * LW;

    logic           v_24;
    along_t         along_24;
    logic [3:0]     ku_24, kv_24, turns_24;
    logic [3:0]     fu_24, fv_24;
    logic [3:0]     ku_24b, kv_24b, turns_24b, fu_24b, fv_24b;

    // After the queue.
    logic           sv [QO+1:OUT];     // there is a pixel in the stage
    /* verilator lint_off UNUSEDSIGNAL */
    along_t         sa [QO+1:OUT];     // what goes with it (each part is used as far as it is needed,
                                       //   and the registers after that are left out by the tools)
    /* verilator lint_on UNUSEDSIGNAL */
    logic [3:0]     fu [QO+1:HIT+2];
    logic [3:0]     fv [QO+1:HIT+4];
    logic [3:0]     fub [QO+1:HIT+2];
    logic [3:0]     fvb [QO+1:HIT+4];

    logic [2*TB-1:0] su0_25, su1_25;
    logic [2*TB-1:0] sv0_25, sv1_25;
    logic [2*TB+1:0] start_25;
    logic [2*TB-1:0] su0_25b, su1_25b;
    logic [2*TB-1:0] sv0_25b, sv1_25b;
    logic [2*TB+1:0] start_25b;
    logic [7:0]      from [QO+2:HIT];      // which quarter each of the four texels comes from
    logic [7:0]      fromb [QO+2:HIT];
    logic [3:0][15:0] texel_30, texel_30b;
    logic [3:0][7:0] tex_32, tex_32b;      // the colour of each lookup
    logic [31:0]     t_33b, tex_33b;       // the second's by itself, as a second texture
    logic [7:0]      t_33 [4];             // the first a stage on,
    logic signed [8:0] gap_33 [4];         //   and the second less the first
    logic [7:0]      tex_33 [4];
    logic [31:0]       kept;            // the first texture's colour, from a pixel's first visit
    logic [31:0]       t1_37, t2_37;    // the two textures' colours
    logic [23:0]       d_38, s_38;      // the two that are combined first,
    logic              on_38;
    logic [2:0]        how_38;
    logic [7:0]        t1a_38, weight_38, alpha_38;     // the first texture's alpha, the second's weight, the pixel's alpha
    logic [23:0]       t2_40;
    logic [7:0]        t1a_41, weight_41;
    logic [23:0]       d_41, s_41;      // and then the third over what they give
    logic              on_41;
    logic [2:0]        how_41;
    logic [31:0]       c_34o, c_35;
    logic signed [8:0] step_35 [3];
    logic [8:0]        weight_35;
    logic [31:0]       c_36;
    logic signed [10:0] share_36 [3];   // the step's share, in whole parts
    logic [23:0]       c_37f;           // in the fog
    logic [7:0]        a_37;

    // The first texture, the vertices' colour and the second texture: in this order, or with the last two exchanged. Without a
    // first texture its place is the colour's.
    rast_over u_over1 (.clk, .on(on_38), .how(how_38), .alpha(weight_38), .own(t1a_38), .s(s_38), .d(d_38), .c(d_41));
    rast_over u_over2 (.clk, .on(on_41), .how(how_41), .alpha(weight_41), .own(t1a_41), .s(s_41), .d(d_41), .c(c_34o[23:0]));

    // How rast_over does a colour combine mode.
    function automatic logic [2:0] way(input logic [2:0] mode);
        return mode[2] ? 3'd6 : (mode[1:0] == 2'd0) ? 3'd3 : (mode[1:0] == 2'd1) ? 3'd4 : (mode[1:0] == 2'd2) ? 3'd7 : 3'd5;
    endfunction

    // What waits for the second of them, and the alpha for both.
    delay_line #(.WIDTH(24), .DELAY(3)) u_wait_t2 (.clk, .in(t2_37[23:0]), .out(t2_40));
    delay_line #(.WIDTH(16), .DELAY(3)) u_wait_weight (.clk, .in({t1a_38, weight_38}), .out({t1a_41, weight_41}));
    delay_line #(.WIDTH(8), .DELAY(6)) u_wait_out (.clk, .in(alpha_38), .out(c_34o[31:24]));

    // What the pixel in stage OVR fades to.
    wire [23:0]        fog_wide = (sa[OVR].fade == 2'd3) ? 24'h808080 : (sa[OVR].fade == 2'd1) ? 24'd0
                                : (sa[OVR].fade == 2'd2) ? 24'hFFFFFF : expand565(fog_color);

    // The amount of fog at the pixel's depth; none for a pixel without fog.
    rast_fog u_fog (
        .clk   (clk),
        .we    (fog_we),
        .at    (fog_at),
        .value (fog_value),
        .on    (sa[FOG-1].fog),
        .depth (sa[FOG-5].z),
        .weight(weight_35)
    );

    rast_queue #(.WIDTH(QW), .DEPTH(DEPTH)) u_queue (
        .clk      (clk),
        .rst      (rst),
        .in_valid (pv[QIN]),
        .in_data  ({along_21, ku_21, kv_21, turns_21, pu_21, pv_21, fu_21, fv_21, ku_21b, kv_21b, turns_21b, pu_21b, pv_21b, fu_21b, fv_21b}),
        .hold     (cache_busy),
        .back     (lk_miss),
        .out_valid(v_24),
        .out_data ({along_24, ku_24, kv_24, turns_24, pu_24, pv_24, fu_24, fv_24, ku_24b, kv_24b, turns_24b, pu_24b, pv_24b, fu_24b, fv_24b}),
        .done     (sv[HIT] && lk_hit)
    );

    // Where a texel is in the memory (the sibling's functions; see there).
    function automatic logic [2*TB-1:0] interleave(input logic [TB-1:0] x, input logic [3:0] turns, input logic is_v);
        logic [2*TB-1:0] out;
        for (int i = 0; i < 2 * TB; i++) begin
            if (5'(i) < {turns, 1'b0})     out[i] = (i[0] == is_v) && x[i/2];
            else if (i - int'(turns) < TB) out[i] = x[i - int'(turns)];
            else                           out[i] = 1'b0;
        end
        return out;
    endfunction

    function automatic logic [2*TB+1:0] starts(input logic [3:0] nu, input logic [3:0] nv);
        logic [2*TB+1:0] out;
        logic [3:0]      apart;
        logic [4:0]      sum;
        apart = (nu > nv) ? nu - nv : nv - nu;
        sum   = 5'(nu) + 5'(nv);
        for (int i = 0; i <= 2 * TB + 1; i++)
            out[i] = (i < int'(apart)) || (i <= int'(sum) && i[0] == apart[0]);
        return out;
    endfunction

    function automatic logic [2*TB+1:0] above(input logic [4:0] size);
        logic [2*TB+1:0] out;
        for (int i = 0; i <= 2 * TB + 1; i++) out[i] = (i > int'(size));
        return out;
    endfunction

    wire [TB-1:0] across_24 = TB'((9'd1 << ku_24) - 9'd1);
    wire [TB-1:0] down_24   = TB'((9'd1 << kv_24) - 9'd1);
    wire [TB-1:0] u0_24     = pu_24.texel;
    wire [TB-1:0] v0_24     = pv_24.texel;
    wire [TB-1:0] u1_24     = (u0_24 + {{(TB-1){pu_24.less}}, !pu_24.still}) & across_24;   // -1, 0 or 1
    wire [TB-1:0] v1_24     = (v0_24 + {{(TB-1){pv_24.less}}, !pv_24.still}) & down_24;
    wire [TB-1:0] across_24b = TB'((9'd1 << ku_24b) - 9'd1);
    wire [TB-1:0] down_24b   = TB'((9'd1 << kv_24b) - 9'd1);
    wire [TB-1:0] u0_24b     = pu_24b.texel;
    wire [TB-1:0] v0_24b     = pv_24b.texel;
    wire [TB-1:0] u1_24b     = (u0_24b + {{(TB-1){pu_24b.less}}, !pu_24b.still}) & across_24b;
    wire [TB-1:0] v1_24b     = (v0_24b + {{(TB-1){pv_24b.less}}, !pv_24b.still}) & down_24b;

    logic [3:0]               need_25, need_25b;
    logic [3:0][2*TB+1:0]     addr_25, addr_25b;
    wire  [1:0]               q00_25 = su0_25[1:0] | sv0_25[1:0] | start_25[1:0];
    wire  [1:0]               q01_25 = su1_25[1:0] | sv0_25[1:0] | start_25[1:0];
    wire  [1:0]               q10_25 = su0_25[1:0] | sv1_25[1:0] | start_25[1:0];
    wire  [1:0]               q11_25 = su1_25[1:0] | sv1_25[1:0] | start_25[1:0];
    wire  [1:0]               q00_25b = su0_25b[1:0] | sv0_25b[1:0] | start_25b[1:0];
    wire  [1:0]               q01_25b = su1_25b[1:0] | sv0_25b[1:0] | start_25b[1:0];
    wire  [1:0]               q10_25b = su0_25b[1:0] | sv1_25b[1:0] | start_25b[1:0];
    wire  [1:0]               q11_25b = su1_25b[1:0] | sv1_25b[1:0] | start_25b[1:0];

    always_comb begin
        for (int qt = 0; qt < 4; qt++) begin
            addr_25[qt] = start_25 | (2*TB+2)'(((su0_25[0] == qt[0]) ? su0_25 : su1_25)
                                              | ((sv0_25[1] == qt[1]) ? sv0_25 : sv1_25));
        end
        for (int qt = 0; qt < 4; qt++) begin
            addr_25b[qt] = start_25b | (2*TB+2)'(((su0_25b[0] == qt[0]) ? su0_25b : su1_25b)
                                                | ((sv0_25b[1] == qt[1]) ? sv0_25b : sv1_25b));
        end
        if (!sa[QO+1].texture)     need_25 = 4'b0000;
        else if (!sa[QO+1].filter) need_25 = 4'b0001 << q00_25;
        else                       need_25 = 4'b1111;
        if (!sa[QO+1].two)          need_25b = 4'b0000;
        else if (!sa[QO+1].filterb) need_25b = 4'b0001 << q00_25b;
        else                        need_25b = 4'b1111;
    end

    // 31 to 34
    rast_bilinear u_filter  (.clk, .texel(texel_30),  .how(sa[HIT+1].how), .fu(fu[HIT+2]),  .fv(fv[HIT+4]),  .color(tex_32));
    rast_bilinear u_filterb (.clk, .texel(texel_30b), .how(sa[HIT+1].howb), .fu(fub[HIT+2]), .fv(fvb[HIT+4]), .color(tex_32b));

    always_ff @(posedge clk) begin
        pv[0] <= emit && !rst;
        for (int i = 1; i <= QIN; i++) pv[i] <= pv[i-1] && !rst;

        // 20
        uq_20     <= filter_19 ? 19'(u_div) - 19'sd8 : 19'(u_div);
        vq_20     <= filter_19 ? 19'(v_div) - 19'sd8 : 19'(v_div);
        filter_20 <= filter_19;
        wrap_20   <= wrap_19;
        ku_20     <= ku_div;
        kv_20     <= kv_div;
        wide_20   <= (TB + 1)'(1) << ku_div;
        high_20   <= (TB + 1)'(1) << kv_div;
        uq_20b    <= filterb_19 ? 19'(ub_div) - 19'sd8 : 19'(ub_div);
        vq_20b    <= filterb_19 ? 19'(vb_div) - 19'sd8 : 19'(vb_div);
        filterb_20 <= filterb_19;
        wrapb_20  <= wrapb_19;
        ku_20b    <= ku_divb;
        kv_20b    <= kv_divb;
        wide_20b  <= (TB + 1)'(1) << ku_divb;
        high_20b  <= (TB + 1)'(1) << kv_divb;

        // 21
        ku_21    <= ku_20;
        kv_21    <= kv_20;
        turns_21 <= (ku_20 < kv_20) ? ku_20 : kv_20;
        pu_21    <= place(uq_20[18:4], wide_20, wrap_20[1:0]);
        pv_21    <= place(vq_20[18:4], high_20, wrap_20[3:2]);
        fu_21    <= filter_20 ? uq_20[3:0] : 4'd0;
        fv_21    <= filter_20 ? vq_20[3:0] : 4'd0;
        ku_21b    <= ku_20b;
        kv_21b    <= kv_20b;
        turns_21b <= (ku_20b < kv_20b) ? ku_20b : kv_20b;
        pu_21b    <= place(uq_20b[18:4], wide_20b, wrapb_20[1:0]);
        pv_21b    <= place(vq_20b[18:4], high_20b, wrapb_20[3:2]);
        fu_21b    <= filterb_20 ? uq_20b[3:0] : 4'd0;
        fv_21b    <= filterb_20 ? vq_20b[3:0] : 4'd0;

        // After the queue. A miss empties stages 25 to 29: the queue gives
        // those pixels again.
        sv[QO+1] <= v_24 && !lk_miss && !rst;
        sa[QO+1] <= along_24;
        fu[QO+1] <= fu_24;
        fv[QO+1] <= fv_24;
        fub[QO+1] <= fu_24b;
        fvb[QO+1] <= fv_24b;
        for (int i = QO + 2; i <= OUT; i++) begin
            if (i <= HIT)          sv[i] <= sv[i-1] && !lk_miss && !rst;
            else if (i == HIT + 1) sv[i] <= sv[i-1] && lk_hit && !rst;
            else                   sv[i] <= sv[i-1] && !rst;
            sa[i] <= sa[i-1];
        end
        // 26, 27: the materials' alphas times the vertices'.
        by_26      <= sa[QO+1].no_vtx      ? 9'd256 : 9'(sa[QO+1].vertex) + 9'd1;
        over_by_26 <= sa[QO+1].over_no_vtx ? 9'd256 : 9'(sa[QO+1].vertex) + 9'd1;
        sa[QO+3].alpha      <= both(sa[QO+2].alpha, by_26);
        sa[QO+3].over_alpha <= both(sa[QO+2].over_alpha, over_by_26);
        for (int i = QO + 2; i <= HIT + 2; i++) begin
            fu[i]  <= fu[i-1];
            fub[i] <= fub[i-1];
        end
        for (int i = QO + 2; i <= HIT + 4; i++) begin
            fv[i]  <= fv[i-1];
            fvb[i] <= fvb[i-1];
        end

        // 25
        su0_25   <= interleave(u0_24, turns_24, 1'b0);
        su1_25   <= interleave(u1_24, turns_24, 1'b0);
        sv0_25   <= interleave(v0_24, turns_24, 1'b1);
        sv1_25   <= interleave(v1_24, turns_24, 1'b1);
        start_25 <= starts(along_24.nu, along_24.nv) & above(5'(ku_24) + 5'(kv_24));
        su0_25b   <= interleave(u0_24b, turns_24b, 1'b0);
        su1_25b   <= interleave(u1_24b, turns_24b, 1'b0);
        sv0_25b   <= interleave(v0_24b, turns_24b, 1'b1);
        sv1_25b   <= interleave(v1_24b, turns_24b, 1'b1);
        start_25b <= starts(along_24.nub, along_24.nvb) & above(5'(ku_24b) + 5'(kv_24b));

        // 26: the cache is asked.
        lk_valid <= sv[QO+1] && !lk_miss && !rst;
        lk_need  <= {need_25b, need_25};
        for (int qt = 0; qt < 4; qt++) begin
            lk_block[qt] <= sa[QO+1].base + BKW'(addr_25[qt][2*TB+1:BLOCK]);
            lk_word[qt]  <= addr_25[qt][BLOCK-1:2];
            lk_block[qt+4] <= sa[QO+1].baseb + BKW'(addr_25b[qt][2*TB+1:BLOCK]);
            lk_word[qt+4]  <= addr_25b[qt][BLOCK-1:2];
        end
        from[QO+2]  <= {q11_25, q10_25, q01_25, q00_25};
        fromb[QO+2] <= {q11_25b, q10_25b, q01_25b, q00_25b};
        for (int i = QO + 3; i <= HIT; i++) begin
            from[i]  <= from[i-1];
            fromb[i] <= fromb[i-1];
        end

        // 30
        for (int k = 0; k < 4; k++) begin
            texel_30[k]  <= lk_data[{1'b0, from[HIT][2*k +: 2]}];
            texel_30b[k] <= lk_data[{1'b1, fromb[HIT][2*k +: 2]}];
        end

        // 35, 36: the two levels. Without a second one the fraction is 0, and what the second filter gives is of no weight.
        for (int ch = 0; ch < 4; ch++) begin
            t_33[ch]   <= tex_32[ch];
            gap_33[ch] <= $signed({1'b0, tex_32b[ch]}) - $signed({1'b0, tex_32[ch]});
            tex_33[ch] <= lerp_level(t_33[ch], gap_33[ch], sa[TEX-1].frac);
        end
        t_33b   <= tex_32b;
        tex_33b <= t_33b;

        // 37: a pixel's two textures, looked up together or one after the other
        if (sv[TEX] && sa[TEX].first) kept <= {tex_33[3], tex_33[2], tex_33[1], tex_33[0]};
        t1_37 <= sa[TEX].second ? kept : {tex_33[3], tex_33[2], tex_33[1], tex_33[0]};
        t2_37 <= sa[TEX].pair ? tex_33b : {tex_33[3], tex_33[2], tex_33[1], tex_33[0]};

        // 38
        d_38      <= sa[TEX+1].textured ? t1_37[23:0] : sa[TEX+1].c;
        s_38      <= sa[TEX+1].last ? t2_37[23:0] : sa[TEX+1].c;
        on_38     <= sa[TEX+1].last || (sa[TEX+1].textured && !(sa[TEX+1].combine[2] && sa[TEX+1].combine[0]));
        how_38    <= sa[TEX+1].last ? sa[TEX+1].over : way(sa[TEX+1].combine);
        t1a_38    <= t1_37[31:24];
        alpha_38  <= both((sa[TEX+1].no_tex || !sa[TEX+1].textured) ? 8'd255 : t1_37[31:24], 9'(sa[TEX+1].alpha) + 9'd1);
        weight_38 <= both(sa[TEX+1].over_no_tex ? 8'd255 : t2_37[31:24], 9'(sa[TEX+1].over_alpha) + 9'd1);

        // 41
        s_41   <= sa[ONE-1].last ? sa[ONE-1].c : t2_40;
        on_41  <= sa[ONE-1].last ? !(sa[ONE-1].combine[2] && sa[ONE-1].combine[0]) : (sa[ONE-1].pair || sa[ONE-1].second);
        how_41 <= sa[ONE-1].last ? way(sa[ONE-1].combine) : sa[ONE-1].over;

        // 45, 46, 47: the fog
        c_35 <= c_34o;
        c_36 <= c_35;
        a_37 <= c_36[31:24];
        for (int ch = 0; ch < 3; ch++) begin
            step_35[ch]      <= $signed({1'b0, fog_wide[8*ch +: 8]}) - $signed({1'b0, c_34o[8*ch +: 8]});
            share_36[ch]     <= share_of(step_35[ch], weight_35);
            c_37f[8*ch +: 8] <= fog_blend(c_36[8*ch +: 8], share_36[ch]);
        end
    end

    assign out_valid = sv[OUT] && !sa[OUT].first;
    assign out_id    = sa[OUT].id;
    assign out_rgb   = c_37f;
    assign out_alpha = a_37;

    always_ff @(posedge clk) begin
        if (rst) begin
            on_the_way <= '0;
            room       <= 1'b1;
        end else begin
            on_the_way <= on_the_way + CW'(emit) - CW'(sv[OUT]);
            room       <= (on_the_way + CW'(emit) - CW'(sv[OUT])) != CW'(DEPTH);
        end
    end

    assign busy = (on_the_way != '0);

    // ---- the pipeline's own claims, checked in simulation -------------------------
`ifndef SYNTHESIS
    logic expect_second;
    always_ff @(posedge clk) begin
        if (rst) expect_second <= 1'b0;
        else if (emit) expect_second <= in_first;
        if (!rst) begin
            assert (!(emit && in_frac != 4'd0 && !(in_texture && in_two && !in_pair)))
                else $error("shade_pipe: a way to the next level, and it is not looked up");
            assert (!(emit && in_two && !in_pair && in_frac == 4'd0))
                else $error("shade_pipe: a next level that has no weight");
            assert (!(emit && (in_first && in_second || in_pair && (in_first || in_second))))
                else $error("shade_pipe: a pixel's visit is of two kinds");
            if (emit) assert (in_second == expect_second)
                else $error("shade_pipe: a pixel's second visit is not right behind its first");
        end
    end
`endif
endmodule
