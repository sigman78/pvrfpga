// Pass 2B's pixel pipeline: a pixel's colour from what its triangle says
// about it.
//
// What comes out is defined by sim/ref_model/pipeline.cpp, shade_pixel(),
// and that is the Voodoo-class project's arithmetic (sim/ref_model/pixel.hpp).
// So is this: the stages below are that project's rast_engine.sv from the
// division to the 16-bit colour, with its units as they are (rast_persp,
// rast_fog, rast_queue, and rast_cache beside this module). What is different
// here:
//
//   - The modes and the texture belong to the pixel, not to registers: in a
//     deferred renderer neighbouring pixels are of different triangles. They
//     travel with the pixel as far as they are needed.
//   - No depth test and no memory address: the pixel is known to be visible, and
//     goes to its position in the tile (`id`, passed through).
//   - A colour channel comes in with ten bits, signed, and is clamped to 0..255
//     here (format.hpp, Record::channel).
//   - Nothing waits at the end: who takes the pixels always can. So the
//     count of pixels on their way only guards the queue.
//
// Stages (a pixel is in each for one clock; the numbers are the sibling's):
//
//   0       taken. S, T and Q go into the division
//   1..19   ... rast_persp, 20 clocks; the rest waits in two delay lines
//   20      u and v, less half a texel if filtered; the level's size
//   21      whole part and fraction; beyond the level's sides: which texel is
//           seen there, and where its neighbour is (`place`). Into the queue
//   22..23  ... rast_queue
//   24      out of the queue
//   25      the four texels' addresses in the level; where the level begins
//   26      the cache is asked
//   27..28  ... rast_cache, three clocks
//   29      the texels are there, or the cache has to fetch: then this pixel
//           and those behind it up to the queue are dropped from the stages
//           and the queue gives them again
//   30      the four in order
//   31, 32  blended (bilinear) by the fraction of u: an upper and a lower colour
//   33, 34  those blended by the fraction of v
//   35, 36  trilinear: blended with the colour from the other level
//   37      times the pixel's own colour
//   38      how far it is from the fog's colour; the amount of fog at its depth
//   39      the two multiplied
//   40      the colour moved that much towards the fog's
//   41      the dithering pattern's number added
//   42      truncated to 16 bits: out
//
// (The sibling has one stage for each of the pairs here, and is done at 38:
// at 100 MHz a difference, its multiplication and the addition after it do
// not fit into one clock. The registers' names below still carry the
// sibling's numbers.)
//
// Trilinear: such a pixel goes through twice, one clock after the other;
// `in_ready` is low for its first clock. The first time it leaves its own
// level's colour at stage 33 and ends there; the second time it brings the
// next level's and is blended.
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
    input  logic [1:0]           in_x,          // the lowest bits of its screen position, for dithering
    input  logic [1:0]           in_y,
    input  logic [15:0]          in_depth,
    input  logic [2:0][9:0]      in_rgb,        // blue, green, red (red highest); signed
    input  logic [31:0]          in_s,
    input  logic [31:0]          in_t,
    input  logic [31:0]          in_q,
    input  logic [15:0]          in_lod,        // where among the texture's MIP levels
    input  logic                 in_texture,
    input  logic                 in_filter,
    input  logic                 in_mip,
    input  logic                 in_trilinear,        // trilinear: a blend of two MIP levels
    input  logic                 in_trilinear_only,   // in_trilinear says it all: texture, levels and the rest are in it
    input  logic                 in_fog,
    input  logic                 in_dither,
    /* verilator lint_off UNUSEDSIGNAL */
    input  logic [AW-1:0]        in_tex_base,   // a multiple of 2**BLOCK
    /* verilator lint_on UNUSEDSIGNAL */
    input  logic [3:0]           in_tex_nu,
    input  logic [3:0]           in_tex_nv,
    input  logic                 in_tex_levels,
    input  logic [3:0]           in_wrap,       // beyond the texture's sides, [1:0] across, [3:2] down:
                                                // 0 it repeats, 1 its edge goes on, 2 it is mirrored

    output logic                 out_valid,
    output logic [IW-1:0]        out_id,
    output logic [15:0]          out_color,
    output logic                 busy,          // pixels are on their way

    // To the texture cache (rast_cache.sv).
    output logic                      lk_valid,
    output logic [3:0]                lk_need,
    output logic [3:0][AW-BLOCK-1:0]  lk_block,
    output logic [3:0][BLOCK-3:0]     lk_word,
    input  logic                      lk_hit,
    input  logic [3:0][15:0]          lk_data,
    input  logic                      lk_miss,
    input  logic                      cache_busy
);
    localparam int unsigned BKW = AW - BLOCK;

    // ---- taking a pixel ---------------------------------------------------------
    localparam int unsigned CW = $clog2(DEPTH + 1);
    logic [CW-1:0] on_the_way;
    logic          room;              // on_the_way != DEPTH, in a register of its own:
                                      // it goes a long way, to whoever sends the pixels

    wire  trilinear = in_trilinear && (in_trilinear_only || (in_texture && in_mip && in_tex_levels));
    logic again;                      // a pixel of two levels has gone in once

    wire  emit = in_valid && room;
    assign in_ready = room && (!trilinear || again);

    always_ff @(posedge clk) begin
        if (rst)       again <= 1'b0;
        else if (emit) again <= trilinear && !again;
    end

    // A colour channel clamped to 0..255.
    function automatic logic [7:0] clamp8(input logic [9:0] ch);
        return ch[9] ? 8'd0 : ch[8] ? 8'd255 : ch[7:0];
    endfunction

    function automatic logic [3:0] bayer(input logic [1:0] row, input logic [1:0] col);
        unique case ({row, col})
            4'h0: return 4'd0;   4'h1: return 4'd8;   4'h2: return 4'd2;   4'h3: return 4'd10;
            4'h4: return 4'd12;  4'h5: return 4'd4;   4'h6: return 4'd14;  4'h7: return 4'd6;
            4'h8: return 4'd3;   4'h9: return 4'd11;  4'hA: return 4'd1;   4'hB: return 4'd9;
            4'hC: return 4'd15;  4'hD: return 4'd7;   4'hE: return 4'd13;  4'hF: return 4'd5;
        endcase
    endfunction

    // ---- the texture coordinates ------------------------------------------------
    localparam int unsigned DIV = 20;

    logic signed [17:0] u_div, v_div;
    logic [3:0]  level_div;
    logic [3:0]  frac_div;

    rast_persp u_persp (
        .clk        (clk),
        .s          (in_s),
        .t          (in_t),
        .q          (in_q),
        .lod_base   (in_lod),
        .last_level ((in_mip && in_tex_levels) ? ((in_tex_nu > in_tex_nv) ? in_tex_nu : in_tex_nv) : 4'd0),
        .next_level (again),
        .u          (u_div),
        .v          (v_div),
        .level      (level_div),
        .lod_frac   (frac_div)
    );

    // ---- small sums (the sibling's) ---------------------------------------------
    function automatic logic [7:0] dither_add(input logic [7:0] ch, input logic [2:0] less, input logic [2:0] little);
        return ch - {5'd0, less} + {5'd0, little};
    endfunction

    function automatic logic [23:0] expand565(input logic [15:0] c);
        return {c[15:11], c[15:13], c[10:5], c[10:9], c[4:0], c[4:2]};
    endfunction

    function automatic logic signed [17:0] times(input logic signed [13:0] d, input logic [3:0] f);
        return (f[0] ? 18'(d)       : 18'sd0) + (f[1] ? 18'(d) <<< 1 : 18'sd0)
             + (f[2] ? 18'(d) <<< 2 : 18'sd0) + (f[3] ? 18'(d) <<< 3 : 18'sd0);
    endfunction

    /* verilator lint_off UNUSEDSIGNAL */
    function automatic logic [11:0] lerp_u(input logic [7:0] from, input logic signed [8:0] gap, input logic [3:0] f);
        logic signed [17:0] sum;
        sum = 18'({from, 4'd0}) + times(14'(gap), f);
        return sum[11:0];
    endfunction

    // An 8-bit channel's f/16, in sixteenths (0..3825). The sibling's `rest`
    // is {ch, 0000} less this, its `with_rest` what was kept plus this.
    function automatic logic [11:0] share16(input logic [7:0] ch, input logic [3:0] f);
        logic signed [17:0] share;
        share = times($signed({6'd0, ch}), f);
        return share[11:0];
    endfunction

    function automatic logic [7:0] lerp_v(input logic [11:0] from, input logic signed [13:0] gap, input logic [3:0] f);
        logic signed [17:0] sum;
        sum = 18'({from, 4'd0}) + times(gap, f) + 18'sd128;
        return sum[15:8];
    endfunction

    // `by1` is the pixel's own colour plus one (1..256), worked out a stage
    // before: the addition in front of the multiplier was too much for a clock.
    function automatic logic [7:0] modulate(input logic [7:0] ch, input logic [8:0] by1);
        logic [16:0] times_by;
        times_by = {9'd0, ch} * {8'd0, by1};
        return times_by[15:8];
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
    localparam int unsigned FOG = TEX + 2;    // 38: has the amount of fog
    localparam int unsigned OUT = FOG + 4;    // 42: the 16-bit colour

    // What goes with the pixel all the way, as one word.
    typedef struct packed {
        logic [15:0]    z;        // depth, for the fog
        logic [IW-1:0]  id;
        logic [23:0]    c;        // its own colour: red, green, blue
        logic [2:0]     t;        // half the dithering pattern's number here
        logic           dither;
        logic           h;        // with two levels: it is here for the first time
        logic           trilinear;      // it is of two levels
        logic           texture;
        logic           filter;
        logic           fog;
        logic [BKW-1:0] base;     // the texture's address, in blocks
        logic [3:0]     nu;
        logic [3:0]     nv;
    } along_t;

    along_t along_in, along_21;
    assign along_in = '{z: in_depth, id: in_id, c: {clamp8(in_rgb[2]), clamp8(in_rgb[1]), clamp8(in_rgb[0])},
                        t: 3'(bayer(in_y, in_x) >> 1), dither: in_dither, h: trilinear && !again, trilinear: trilinear,
                        texture: in_texture, filter: in_filter, fog: in_fog, base: in_tex_base[AW-1:BLOCK],
                        nu: in_tex_nu, nv: in_tex_nv};

    delay_line #(.WIDTH($bits(along_t)), .DELAY(QIN + 1)) u_wait (
        .clk, .in(along_in), .out(along_21)
    );

    // What the stages around the division's end need of it, two clocks earlier.
    logic [3:0] nu_19, nv_19, wrap_19, wrap_20;
    logic       filter_19, filter_20;

    delay_line #(.WIDTH(13), .DELAY(QIN - 1)) u_early (
        .clk, .in({in_wrap, in_tex_nu, in_tex_nv, in_filter}), .out({wrap_19, nu_19, nv_19, filter_19})
    );

    logic           pv [0:QIN];        // there is a pixel in the stage

    logic signed [18:0] uq_20, vq_20;
    logic [3:0]     ku_20, kv_20;
    logic [TB:0]    wide_20, high_20;  // the level's size, 1 << ku and 1 << kv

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
    logic [3:0]     fl_20, fl_21;
    logic [3:0]     fu_21, fv_21;

    wire [3:0]      ku_div = (nu_19 > level_div) ? nu_19 - level_div : 4'd0;
    wire [3:0]      kv_div = (nv_19 > level_div) ? nv_19 - level_div : 4'd0;

    // The queue, and what comes out of it.
    localparam int unsigned QW = $bits(along_t) + 4 + 12 + 2 * $bits(place_t) + 8;

    logic           v_24;
    along_t         along_24;
    logic [3:0]     fl_24;
    logic [3:0]     ku_24, kv_24, turns_24;
    logic [3:0]     fu_24, fv_24;

    // After the queue.
    logic           sv [QO+1:OUT];     // there is a pixel in the stage
    /* verilator lint_off UNUSEDSIGNAL */
    along_t         sa [QO+1:OUT];     // what goes with it (each part is used as far as it is needed,
                                       //   and the registers after that are left out by the tools)
    /* verilator lint_on UNUSEDSIGNAL */
    logic [3:0]     fl [QO+1:MIX];
    logic [3:0]     fu [QO+1:HIT+2];
    logic [3:0]     fv [QO+1:HIT+4];

    logic [2*TB-1:0] su0_25, su1_25;
    logic [2*TB-1:0] sv0_25, sv1_25;
    logic [2*TB+1:0] start_25;
    logic [7:0]      from [QO+2:HIT];
    logic [15:0]    t00_30, t01_30, t10_30, t11_30;
    logic signed [8:0] gapu_30 [3], gapl_30 [3];   // the right texel's channel less the left's
    logic [7:0]     leftu_30 [3], leftl_30 [3];
    logic [11:0]    upper_31 [3];
    logic [11:0]    lower_31 [3];
    logic signed [13:0] gap_32 [3];    // the lower less the upper
    logic [11:0]    up_32 [3];
    logic [7:0]     tex_32 [3];
    logic [11:0]    share_33 [3];      // the colour's f/16, in sixteenths
    logic [7:0]     t_33 [3];          // the colour itself, a stage on
    logic [11:0]    own_33 [3];
    logic           merged;
    logic [7:0]     tex_33 [3];
    logic [23:0]       c_34, c_35;
    logic [8:0]        by1 [3];         // the colour's channels plus one, for stage TEX
    logic signed [8:0] step_35 [3];
    logic [8:0]        weight_35;
    logic [23:0]       c_36;
    logic signed [10:0] share_36 [3];   // the step's share, in whole parts
    logic [23:0]       c_37f;           // in the fog
    /* verilator lint_off UNUSEDSIGNAL */
    logic [23:0]       c_37;
    /* verilator lint_on UNUSEDSIGNAL */
    logic [15:0]       c_38;

    wire [23:0]        fog_wide = expand565(fog_color);

    // The amount of fog at the pixel's depth; none for a pixel without fog.
    rast_fog u_fog (
        .clk   (clk),
        .we    (fog_we),
        .at    (fog_at),
        .value (fog_value),
        .on    (sa[FOG-1].fog),
        .depth (sa[FOG-4].z),
        .weight(weight_35)
    );

    rast_queue #(.WIDTH(QW), .DEPTH(DEPTH)) u_queue (
        .clk      (clk),
        .rst      (rst),
        .in_valid (pv[QIN]),
        .in_data  ({along_21, fl_21, ku_21, kv_21, turns_21, pu_21, pv_21, fu_21, fv_21}),
        .hold     (cache_busy),
        .back     (lk_miss),
        .out_valid(v_24),
        .out_data ({along_24, fl_24, ku_24, kv_24, turns_24, pu_24, pv_24, fu_24, fv_24}),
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

    logic [3:0]               need_25;
    logic [3:0][2*TB+1:0]     addr_25;
    wire  [1:0]               q00_25 = su0_25[1:0] | sv0_25[1:0] | start_25[1:0];
    wire  [1:0]               q01_25 = su1_25[1:0] | sv0_25[1:0] | start_25[1:0];
    wire  [1:0]               q10_25 = su0_25[1:0] | sv1_25[1:0] | start_25[1:0];
    wire  [1:0]               q11_25 = su1_25[1:0] | sv1_25[1:0] | start_25[1:0];

    always_comb begin
        for (int qt = 0; qt < 4; qt++) begin
            addr_25[qt] = start_25 | (2*TB+2)'(((su0_25[0] == qt[0]) ? su0_25 : su1_25)
                                              | ((sv0_25[1] == qt[1]) ? sv0_25 : sv1_25));
        end
        if (!sa[QO+1].texture)     need_25 = 4'b0000;
        else if (!sa[QO+1].filter) need_25 = 4'b0001 << q00_25;
        else                       need_25 = 4'b1111;
    end

    wire [23:0]     t00 = expand565(t00_30);
    wire [23:0]     t01 = expand565(t01_30);
    wire [23:0]     t10 = expand565(t10_30);
    wire [23:0]     t11 = expand565(t11_30);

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
        fl_20     <= frac_div;
        wide_20   <= (TB + 1)'(1) << ku_div;
        high_20   <= (TB + 1)'(1) << kv_div;

        // 21
        ku_21    <= ku_20;
        kv_21    <= kv_20;
        turns_21 <= (ku_20 < kv_20) ? ku_20 : kv_20;
        fl_21    <= fl_20;
        pu_21    <= place(uq_20[18:4], wide_20, wrap_20[1:0]);
        pv_21    <= place(vq_20[18:4], high_20, wrap_20[3:2]);
        fu_21    <= filter_20 ? uq_20[3:0] : 4'd0;
        fv_21    <= filter_20 ? vq_20[3:0] : 4'd0;

        // After the queue. A miss empties stages 25 to 29: the queue gives
        // those pixels again.
        sv[QO+1] <= v_24 && !lk_miss && !rst;
        sa[QO+1] <= along_24;
        fl[QO+1] <= fl_24;
        fu[QO+1] <= fu_24;
        fv[QO+1] <= fv_24;
        for (int i = QO + 2; i <= OUT; i++) begin
            if (i <= HIT)          sv[i] <= sv[i-1] && !lk_miss && !rst;
            else if (i == HIT + 1) sv[i] <= sv[i-1] && lk_hit && !rst;
            else if (i == TEX)     sv[i] <= sv[i-1] && !sa[TEX-1].h && !rst;   // the first time ends here
            else                   sv[i] <= sv[i-1] && !rst;
            sa[i] <= sa[i-1];
        end
        for (int i = QO + 2; i <= MIX; i++)     fl[i] <= fl[i-1];
        for (int i = QO + 2; i <= HIT + 2; i++) fu[i] <= fu[i-1];
        for (int i = QO + 2; i <= HIT + 4; i++) fv[i] <= fv[i-1];

        // 25
        su0_25   <= interleave(u0_24, turns_24, 1'b0);
        su1_25   <= interleave(u1_24, turns_24, 1'b0);
        sv0_25   <= interleave(v0_24, turns_24, 1'b1);
        sv1_25   <= interleave(v1_24, turns_24, 1'b1);
        start_25 <= starts(along_24.nu, along_24.nv) & above(5'(ku_24) + 5'(kv_24));

        // 26: the cache is asked.
        lk_valid <= sv[QO+1] && !lk_miss && !rst;
        lk_need  <= need_25;
        for (int qt = 0; qt < 4; qt++) begin
            lk_block[qt] <= sa[QO+1].base + BKW'(addr_25[qt][2*TB+1:BLOCK]);
            lk_word[qt]  <= addr_25[qt][BLOCK-1:2];
        end
        from[QO+2] <= {q11_25, q10_25, q01_25, q00_25};
        for (int i = QO + 3; i <= HIT; i++) from[i] <= from[i-1];

        // 30
        t00_30 <= lk_data[from[HIT][1:0]];
        t01_30 <= lk_data[from[HIT][3:2]];
        t10_30 <= lk_data[from[HIT][5:4]];
        t11_30 <= lk_data[from[HIT][7:6]];

        // 31, 32, 33, 34
        for (int ch = 0; ch < 3; ch++) begin
            gapu_30[ch]  <= $signed({1'b0, t01[8*ch +: 8]}) - $signed({1'b0, t00[8*ch +: 8]});
            gapl_30[ch]  <= $signed({1'b0, t11[8*ch +: 8]}) - $signed({1'b0, t10[8*ch +: 8]});
            leftu_30[ch] <= t00[8*ch +: 8];
            leftl_30[ch] <= t10[8*ch +: 8];
            upper_31[ch] <= lerp_u(leftu_30[ch], gapu_30[ch], fu[HIT+2]);
            lower_31[ch] <= lerp_u(leftl_30[ch], gapl_30[ch], fu[HIT+2]);
            gap_32[ch]   <= $signed({2'd0, lower_31[ch]}) - $signed({2'd0, upper_31[ch]});
            up_32[ch]    <= upper_31[ch];
            tex_32[ch]   <= lerp_v(up_32[ch], gap_32[ch], fv[HIT+4]);
        end

        // 33, 34: the two levels. First the colour's f/16 (four shifted copies
        // added up), then what is done with it: the first visit keeps the
        // colour less that share, the second adds its own share to what was
        // kept. (One stage in the sibling; at 100 MHz it is two.)
        for (int ch = 0; ch < 3; ch++) begin
            share_33[ch] <= share16(tex_32[ch], fl[MIX]);
            t_33[ch]     <= tex_32[ch];
            if (sv[TEX-1] && sa[TEX-1].h) own_33[ch] <= {t_33[ch], 4'd0} - share_33[ch];
            tex_33[ch] <= sa[TEX-1].trilinear ? 8'((own_33[ch] + share_33[ch]) >> 4) : t_33[ch];
        end
        merged <= sv[TEX-1] && sa[TEX-1].h && !rst;

        // 34
        c_34 <= sa[TEX].texture ? {modulate(tex_33[2], by1[2]), modulate(tex_33[1], by1[1]),
                                   modulate(tex_33[0], by1[0])}
                                : sa[TEX].c;

        // 35, 36, 37: the fog
        for (int ch = 0; ch < 3; ch++) by1[ch] <= 9'(sa[TEX-1].c[8*ch +: 8]) + 9'd1;
        c_35 <= c_34;
        c_36 <= c_35;
        for (int ch = 0; ch < 3; ch++) begin
            step_35[ch]      <= $signed({1'b0, fog_wide[8*ch +: 8]}) - $signed({1'b0, c_34[8*ch +: 8]});
            share_36[ch]     <= share_of(step_35[ch], weight_35);
            c_37f[8*ch +: 8] <= fog_blend(c_36[8*ch +: 8], share_36[ch]);
        end

        // 38, 39
        c_37 <= {dither_add(c_37f[23:16], sa[FOG+2].dither ? c_37f[23:21] : 3'd0,         sa[FOG+2].dither ? sa[FOG+2].t : 3'd0),
                 dither_add(c_37f[15:8],  sa[FOG+2].dither ? {1'b0, c_37f[15:14]} : 3'd0, sa[FOG+2].dither ? {1'b0, sa[FOG+2].t[2:1]} : 3'd0),
                 dither_add(c_37f[7:0],   sa[FOG+2].dither ? c_37f[7:5] : 3'd0,           sa[FOG+2].dither ? sa[FOG+2].t : 3'd0)};
        c_38 <= {c_37[23:19], c_37[15:10], c_37[7:3]};
    end

    assign out_valid = sv[OUT];
    assign out_id    = sa[OUT].id;
    assign out_color = c_38;

    always_ff @(posedge clk) begin
        if (rst) begin
            on_the_way <= '0;
            room       <= 1'b1;
        end else begin
            on_the_way <= on_the_way + CW'(emit) - CW'(merged) - CW'(out_valid);
            room       <= (on_the_way + CW'(emit) - CW'(merged) - CW'(out_valid)) != CW'(DEPTH);
        end
    end

    assign busy = (on_the_way != '0);

    // ---- the pipeline's own claims, checked in simulation -------------------------
`ifndef SYNTHESIS
    logic [3:0] f_first;
    always_ff @(posedge clk) if (sv[MIX] && sa[MIX].h) f_first <= fl[MIX];

    always_ff @(posedge clk) begin
        if (!rst) begin
            assert (!(sv[MIX] && sa[MIX].trilinear && !sa[MIX].h && fl[MIX] != f_first))
                else $error("with trilinear levels, a pixel's second visit has another fraction than its first");
        end
    end
`endif
endmodule
