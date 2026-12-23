// Triangle set-up for Pass 2B: from a triangle's number to its shading
// record, out of the vertices in block RAM (rtl/tile/tile_load.sv).
//
// What comes out is sim/ref_model/indexed.cpp, board_setup, word for word:
// the shading record (sim/ref_model/format.hpp: planes of start, step
// across and step down for red, green, blue, S, T, Q; the modes with the MIP
// word; the texture; the blending; the same of a second texture, with S
// and T of its own; and the alpha's plane). It is only asked for triangles
// that Pass 2A found visible, so nothing is culled here.
//
//   area    as in tile_setup; below 0: vertices 1 and 2 change places
//   Q, S, T on one scale: each vertex's q, s, t shifted left by 7 and right by
//           its exponent less the smallest of the three
//   a colour or an alpha in perspective: times its vertex's Q, by 2**8, rounded; a whole number, as Q, S and T are
//   a plane through the values v0, v1, v2 (a linear colour times 2**16):
//           across = (v1 - v0) dy2 - (v2 - v0) dy1,
//           down   = (v2 - v0) dx1 - (v1 - v0) dx2;
//           a step is 16 across / area, done as a product with the reciprocal
//           of the area's upper 16 bits (rast_recip) and a shift, rounded; 36
//           bits are kept; the start is
//           v0 (+ 1/2 for a linear colour) + (step_x (8 - x0) + step_y (8 - y0)) / 16
//   the MIP word, unless the material names a level: with S3, T3, Q3 the
//           sums of the three vertices' values, for each direction
//           gu = ss Q3 - S3 qs, gv = ts Q3 - T3 qs; the larger of the two, or
//           7/8 of it plus half the smaller if that is more; of the larger of
//           the two directions, 16 times the place of its first 1 plus a
//           table of 16 for the four bits below, plus a constant and the
//           material's bias
//
// One triangle at a time. The planes go one behind the other through one
// line of stages (13 clocks, 18 multipliers), the first when the reciprocal
// is nearly there; the eight products of the MIP word go through one
// multiplier of 34 x 34 bits. From `start` to `done`: 44 clocks without a
// texture, 47 with mipmapping disabled or one level only, 70 with the MIP word. With a second
// texture there are eight planes, 49 clocks, or 71 with a MIP word for the first; one for the second goes
// through the same multiplier behind that, 24 more. If the vertices have an alpha other than 255, that is one plane more behind the others:
// a clock more, unless the MIP word takes longer anyway. Colours in perspective take their products on the way to the planes' stages, and no clock;
// without any texture there is Q's plane too then, one clock more.
module tile_attr (
    input  logic          clk,
    input  logic          rst,        // synchronous, active high

    input  logic          start,      // one clock, not while busy
    input  logic [11:0]   triangle,
    output logic          busy,
    output logic          done,       // one clock: `record` is there
    output logic [1055:0] record,     // holds until the next `start`

    // The memories.
    output logic [11:0]   tri_raddr,
    input  logic [43:0]   tri_q,
    output logic [11:0]   vtx_raddr,  // positions and attributes
    input  logic [31:0]   pos_q,      // [13:0] x, [27:14] y, [31:28] e
    input  logic [143:0]  att_q,
    output logic [7:0]    look_raddr,
    input  logic [105:0]  look_q
);
    logic [6:0] step;                 // the clock within a triangle; 0: idle

    // ---- the vertices ---------------------------------------------------------------
    logic [11:0] v1, v2;
    logic [13:0] x [3], y [3];
    logic [3:0]  e [3];
    logic [23:0] colour [3];          // [7:0] red, [15:8] green, [23:16] blue
    logic [7:0]  alpha [3];
    logic        with_alpha;          // one of them is not 255
    logic [6:0]  planes_end;          // the clock in which the last plane comes to stage L
    logic [23:0] q24 [3];
    logic signed [23:0] s24 [3], t24 [3];
    /* verilator lint_off UNUSEDSIGNAL */
    logic [105:0] look, look2;         // the material, and the second one
    /* verilator lint_on UNUSEDSIGNAL */

    wire textured = look[0];
    wire fixed    = !(look[2] && look[8]);   // no LOD to be worked out: mipmapping is disabled, or there is one level only
    wire second   = (look[96:89] != 8'd0);
    wire persp    = look[9];          // vertex colour and vertex alpha in perspective
    wire fixed2   = !(look2[2] && look2[8]);
    logic phase;                             // the MIP word being worked out is the second texture's
    logic [15:0] lod1;                       // the first's, meanwhile
    logic [19:0] s24a [3], t24a [3];         // the vertices' second pair of coordinates, without their lowest 4 bits,
    logic signed [23:0] s24b [3], t24b [3];  //   and the second texture's: that or the first, times its factor
    logic signed [31:0] sbv [3], tbv [3];
    logic signed [33:0] s3b, t3b;

    // Q, S, T on the triangle's scale.
    logic [3:0]         emin, by [3];
    logic signed [31:0] qv [3], sv [3], tv [3];
    logic signed [33:0] s3, t3, q3;

    function automatic logic [3:0] least4(input logic [3:0] a, input logic [3:0] b, input logic [3:0] c);
        logic [3:0] m;
        m = (a < b) ? a : b;
        return (m < c) ? m : c;
    endfunction

    // ---- differences, the area, its reciprocal ----------------------------------------
    logic signed [14:0] dx1, dx2, dy1, dy2;
    logic signed [29:0] m1, m2;
    logic signed [30:0] area;
    logic [31:0]        area_abs;
    logic [4:0]         zeros, zeros_r;
    always_comb begin
        zeros = 5'd31;
        for (int i = 0; i < 32; i++)
            if (area_abs[i]) zeros = 5'(31 - i);
    end
    /* verilator lint_off UNUSEDSIGNAL */
    wire [31:0]  normal = area_abs << zeros_r;
    /* verilator lint_on UNUSEDSIGNAL */
    logic [14:0] mantissa;
    logic [5:0]  back;                // a product is shifted right by this
    logic signed [67:0] half;         // and this added first: rounded to the nearest
    logic [16:0] recip;
    logic [14:0] mx, my;              // 8 - x0, 8 - y0: 15 bits with their sign

    rast_recip u_recip (.clk, .mantissa, .r(recip));

    // ---- the planes' stages -----------------------------------------------------------
    // Plane k's values are chosen in clock 28 + k; it is in stage A in clock 29 + k and in the last, L, in
    // clock 41 + k. Which plane is where is counted in registers of its own, not worked out of `step`.
    function automatic logic signed [31:0] value(input logic [3:0] k, input logic [1:0] v);
        unique case (k)
            4'd0:    return {8'd0, colour[v][7:0], 16'd0};
            4'd1:    return {8'd0, colour[v][15:8], 16'd0};
            4'd2:    return {8'd0, colour[v][23:16], 16'd0};
            4'd3:    return sv[v];
            4'd4:    return tv[v];
            4'd5:    return qv[v];
            4'd6:    return sbv[v];
            4'd7:    return tbv[v];
            default: return {8'd0, alpha[v], 16'd0};
        endcase
    endfunction
    // The plane behind plane k: the alpha's, 8, comes behind the last that the triangle has. Without a texture that is blue's,
    // or, with colours in perspective, Q's.
    function automatic logic [3:0] next(input logic [3:0] k);
        if (!second && k == 4'd2 && !textured) return persp ? 4'd5 : 4'd8;
        return (!second && k == 4'd5) ? 4'd8 : k + 4'd1;
    endfunction
    function automatic logic is_colour(input logic [3:0] k);
        return k < 4'd3 || k == 4'd8;
    endfunction
    /* verilator lint_off UNUSEDSIGNAL */
    function automatic logic [7:0] channel(input logic [3:0] k, input logic [1:0] v);
        return k[3] ? alpha[v] : k[1] ? colour[v][23:16] : k[0] ? colour[v][15:8] : colour[v][7:0];
    endfunction
    /* verilator lint_on UNUSEDSIGNAL */

    // The colours times Q, three clocks ahead of the choice: plane k's channels are chosen in clock 25 + k.
    logic [3:0]  kp;
    logic [7:0]  channel_p [3];
    logic [25:0] low_p [3];
    logic [21:0] high_p [3];
    /* verilator lint_off UNUSEDSIGNAL */
    logic [39:0] full_p [3];
    /* verilator lint_on UNUSEDSIGNAL */
    logic [31:0] times_q [3];
    always_comb for (int v = 0; v < 3; v++) full_p[v] = {high_p[v], 18'd0} + 40'(low_p[v]) + 40'd128;
    always_ff @(posedge clk) begin
        kp <= (step == 7'd24) ? 4'd0 : next(kp);
        for (int v = 0; v < 3; v++) begin
            channel_p[v] <= channel(kp, 2'(v));
            low_p[v]     <= channel_p[v] * qv[v][17:0];
            high_p[v]    <= channel_p[v] * qv[v][31:18];
            times_q[v]   <= full_p[v][39:8];
        end
    end

    logic [3:0]         k0, kk, kl;        // the plane whose values are chosen, the plane in stage K, in stage L
    logic               l_on;              // a plane is in stage L
    logic signed [31:0] va0, va1, va2;     // its three values
    logic [31:0]        base;              // K: its start at vertex 0
    logic [31:0]        va0_k;             // va0, when the plane is there
    delay_line #(.WIDTH(32), .DELAY(11)) u_base (.clk, .in(va0), .out(va0_k));

    logic signed [32:0] pd1, pd2;                    // A: v1 - v0, v2 - v0
    logic signed [32:0] b1l, b2l, b3l, b4l;          // B: the four products, in two parts
    logic signed [30:0] b1h, b2h, b3h, b4h;
    logic signed [47:0] n1, n2, n3, n4;              // C
    logic signed [48:0] across, down;                // D
    logic [33:0]        xl, xm, yl, ym;              // E: times the reciprocal, in three parts
    logic signed [32:0] xh, yh;
    logic signed [50:0] xhm, yhm;                    // F1
    logic [33:0]        xll, yll;
    logic signed [67:0] px, py;                      // F2
    /* verilator lint_off UNUSEDSIGNAL */
    logic signed [67:0] rx, ry;                      // G
    wire  signed [67:0] rx_s = rx >>> back;
    wire  signed [67:0] ry_s = ry >>> back;
    logic [32:0]        sxh, syh;
    /* verilator lint_on UNUSEDSIGNAL */
    logic [35:0]        sx, sy;                      // H: the steps, 36 bits of them
    logic [32:0]        sxl, syl;                    // I: a step times mx or my, in two parts
    logic [31:0]        sx1, sy1, sx2, sy2, sx3, sy3;
    logic [35:0]        tx, ty;                      // J
    /* verilator lint_off UNUSEDSIGNAL */
    logic [35:0]        tsum;                        // K
    /* verilator lint_on UNUSEDSIGNAL */

    logic [95:0] plane [9];                          // L: [31:0] start, [63:32] step across, [95:64] step down

    always_ff @(posedge clk) begin
        k0   <= (step == 7'd27) ? 4'd0 : next(k0);
        kk   <= (step == 7'd39) ? 4'd0 : next(kk);
        kl   <= kk;
        l_on <= (step >= 7'd40 && step < planes_end) && !phase;
        va0  <= (persp && is_colour(k0)) ? times_q[0] : value(k0, 2'd0);
        va1  <= (persp && is_colour(k0)) ? times_q[1] : value(k0, 2'd1);
        va2  <= (persp && is_colour(k0)) ? times_q[2] : value(k0, 2'd2);
        // A
        pd1 <= 33'(va1) - 33'(va0);
        pd2 <= 33'(va2) - 33'(va0);
        // B
        b1l <= $signed({1'b0, pd1[16:0]}) * dy2;
        b1h <= $signed(pd1[32:17]) * dy2;
        b2l <= $signed({1'b0, pd2[16:0]}) * dy1;
        b2h <= $signed(pd2[32:17]) * dy1;
        b3l <= $signed({1'b0, pd2[16:0]}) * dx1;
        b3h <= $signed(pd2[32:17]) * dx1;
        b4l <= $signed({1'b0, pd1[16:0]}) * dx2;
        b4h <= $signed(pd1[32:17]) * dx2;
        // C
        n1 <= (48'(b1h) <<< 17) + 48'(b1l);
        n2 <= (48'(b2h) <<< 17) + 48'(b2l);
        n3 <= (48'(b3h) <<< 17) + 48'(b3l);
        n4 <= (48'(b4h) <<< 17) + 48'(b4l);
        // D
        across <= 49'(n1) - 49'(n2);
        down   <= 49'(n3) - 49'(n4);
        // E
        xl <= across[16:0] * recip;
        xm <= across[33:17] * recip;
        xh <= $signed(across[48:34]) * $signed({1'b0, recip});
        yl <= down[16:0] * recip;
        ym <= down[33:17] * recip;
        yh <= $signed(down[48:34]) * $signed({1'b0, recip});
        // F1, F2
        xhm <= (51'(xh) <<< 17) + $signed({17'd0, xm});
        xll <= xl;
        yhm <= (51'(yh) <<< 17) + $signed({17'd0, ym});
        yll <= yl;
        px  <= (68'(xhm) <<< 17) + $signed({34'd0, xll});
        py  <= (68'(yhm) <<< 17) + $signed({34'd0, yll});
        // G
        rx <= px + half;
        ry <= py + half;
        // H
        sx <= rx_s[35:0];
        sy <= ry_s[35:0];
        // I: the steps times the way from vertex 0 to pixel (0, 0)'s centre.
        // Modulo 2**36 a number below 0 is its 15 bits less 2**15.
        sxl <= sx[17:0] * mx;
        sxh <= sx[35:18] * mx;
        syl <= sy[17:0] * my;
        syh <= sy[35:18] * my;
        sx1 <= sx[31:0];
        sy1 <= sy[31:0];
        // J
        tx  <= 36'(sxl) + {sxh[17:0], 18'd0} - (mx[14] ? {sx1[20:0], 15'd0} : 36'd0);
        ty  <= 36'(syl) + {syh[17:0], 18'd0} - (my[14] ? {sy1[20:0], 15'd0} : 36'd0);
        sx2 <= sx1;
        sy2 <= sy1;
        // K
        tsum <= tx + ty;
        base <= va0_k + ((!persp && is_colour(kk)) ? 32'h8000 : 32'd0);
        sx3  <= sx2;
        sy3  <= sy2;
        // L
        if (l_on) plane[kl] <= {sy3, sx3, base + tsum[35:4]};
        // (Without a texture S, T and Q are nothing.)
        if (step == 7'd14 && !textured) begin
            plane[3] <= '0;
            plane[4] <= '0;
            plane[5] <= '0;
        end
        if (step == 7'd14 && !second) begin
            plane[6] <= '0;
            plane[7] <= '0;
        end
        if (step == 7'd14) plane[8] <= {64'd0, 32'h00FF8000};     // 255 everywhere
    end

    // ---- the MIP word -----------------------------------------------------------------
    // Product j is asked for in clock 47 + j and there in clock 51 + j.
    wire [2:0] kj = step[2:0] + 3'd1;      // (47 is 7 modulo 8)
    // (In registers, a clock before they are used: of the two textures' planes one.)
    logic [63:0] s_steps, t_steps;
    always_ff @(posedge clk) begin
        s_steps <= phase ? plane[6][95:32] : plane[3][95:32];
        t_steps <= phase ? plane[7][95:32] : plane[4][95:32];
    end
    wire signed [31:0] ss = kj[2] ? $signed(s_steps[63:32]) : $signed(s_steps[31:0]);
    wire signed [31:0] ts = kj[2] ? $signed(t_steps[63:32]) : $signed(t_steps[31:0]);
    wire signed [31:0] qs = kj[2] ? $signed(plane[5][95:64]) : $signed(plane[5][63:32]);

    logic signed [33:0] ma, mb;
    logic [33:0]        pll, ll2;
    logic signed [34:0] plh, phl;
    logic signed [33:0] phh, hh2;
    logic signed [35:0] mid;
    logic signed [67:0] prod, prod_before;
    logic signed [68:0] g;
    logic [67:0]        gu, gv, larger, smaller, part, cand, best, most;
    logic [6:0]         first;
    logic [3:0]         below;
    logic signed [17:0] sum, sum_part;   // the sum, and it without the table's number
    logic [15:0]        lod;

    wire [67:0] g_abs = g[68] ? 68'(-g) : 68'(g);

    // The place of `most`'s first 1, in two clocks: in each quarter of 17 bits, then the highest quarter
    // that has one.
    logic [3:0] quarter_any, quarter_any_c;
    logic [4:0] quarter_at [4], quarter_at_c [4];
    logic [6:0] first_c;
    // And the four bits below it: the quarter's part of the bits with the first, those of that part with the second. (All
    // of the way in one clock, 72 bits by up to 67, was the longest path of most placements.)
    logic [4:0]  at, at_c;
    logic [19:0] near, near_c;
    always_comb begin
        for (int c = 0; c < 4; c++) begin
            quarter_any_c[c] = |most[17 * c +: 17];
            quarter_at_c[c]  = 5'd0;
            for (int i = 0; i < 17; i++)
                if (most[17 * c + i]) quarter_at_c[c] = 5'(i);
        end
        first_c = 7'd0;
        at_c    = 5'd0;
        near_c  = {most[15:0], 4'd0};
        for (int c = 0; c < 4; c++)
            if (quarter_any[c]) begin
                first_c = 7'(17 * c) + 7'(quarter_at[c]);
                at_c    = quarter_at[c];
                near_c  = 20'({most, 4'd0} >> (17 * c));
            end
    end
    /* verilator lint_off UNUSEDSIGNAL */
    wire [19:0] under = near >> at;
    /* verilator lint_on UNUSEDSIGNAL */

    // 16 log2(1 + (i + 1/2) / 16), rounded.
    function automatic logic [4:0] log_table(input logic [3:0] i);
        unique case (i)
            4'd0:  return 5'd1;
            4'd1:  return 5'd2;
            4'd2:  return 5'd3;
            4'd3:  return 5'd5;
            4'd4:  return 5'd6;
            4'd5:  return 5'd7;
            4'd6:  return 5'd8;
            4'd7:  return 5'd9;
            4'd8:  return 5'd10;
            4'd9:  return 5'd11;
            4'd10: return 5'd12;
            4'd11: return 5'd13;
            4'd12: return 5'd13;
            4'd13: return 5'd14;
            4'd14: return 5'd15;
            default: return 5'd16;
        endcase
    endfunction

    always_ff @(posedge clk) begin
        unique case (kj[1:0])
            2'd0:    begin ma <= 34'(ss); mb <= q3; end
            2'd1:    begin ma <= phase ? s3b : s3; mb <= 34'(qs); end
            2'd2:    begin ma <= 34'(ts); mb <= q3; end
            default: begin ma <= phase ? t3b : t3; mb <= 34'(qs); end
        endcase
        pll <= ma[16:0] * mb[16:0];
        plh <= $signed({1'b0, ma[16:0]}) * $signed(mb[33:17]);
        phl <= $signed(ma[33:17]) * $signed({1'b0, mb[16:0]});
        phh <= $signed(ma[33:17]) * $signed(mb[33:17]);
        mid <= 36'(plh) + 36'(phl);
        hh2 <= phh;
        ll2 <= pll;
        prod        <= $signed({hh2, ll2}) + (68'(mid) <<< 17);
        prod_before <= prod;
    end

    assign busy = (step != 7'd0);

    logic [43:0] tri_r;
    logic [31:0] pos_r;
    logic [143:0] att_r;
    logic [105:0] look_r;

    // A vertex's coordinate for the second texture, by its material `m`.
    function automatic logic [23:0] chosen(input logic [2:0] m, input logic [23:0] one, input logic [19:0] two);
        return (m[0] ? {two, 4'd0} : one) << m[2:1];
    endfunction

    always_ff @(posedge clk) begin
        tri_r  <= tri_q;
        pos_r  <= pos_q;
        att_r  <= att_q;
        look_r <= look_q;
        done   <= 1'b0;
        if (step != 7'd0) step <= step + 7'd1;

        unique case (step)
            // The triangle, then its three vertices and its material. A memory's word goes into a register
            // before anything is done with it.
            7'd4: begin
                vtx_raddr  <= tri_r[11:0];
                v1         <= tri_r[23:12];
                v2         <= tri_r[35:24];
                look_raddr <= tri_r[43:36];
            end
            7'd5: vtx_raddr <= v1;
            7'd6: vtx_raddr <= v2;
            7'd8: begin
                {e[0], y[0], x[0]}                <= pos_r;
                {alpha[0], t24a[0], s24a[0], colour[0], t24[0], s24[0], q24[0]} <= att_r;
                look                              <= look_r;
                look_raddr                        <= look_r[96:89];      // the second material's turn
                phase                             <= 1'b0;
            end
            7'd9: begin
                {e[1], y[1], x[1]}                <= pos_r;
                {alpha[1], t24a[1], s24a[1], colour[1], t24[1], s24[1], q24[1]} <= att_r;
            end
            7'd10: begin
                {e[2], y[2], x[2]}                <= pos_r;
                {alpha[2], t24a[2], s24a[2], colour[2], t24[2], s24[2], q24[2]} <= att_r;
            end
            7'd11: begin
                dx1  <= $signed({1'b0, x[1]}) - $signed({1'b0, x[0]});
                dx2  <= $signed({1'b0, x[2]}) - $signed({1'b0, x[0]});
                dy1  <= $signed({1'b0, y[1]}) - $signed({1'b0, y[0]});
                dy2  <= $signed({1'b0, y[2]}) - $signed({1'b0, y[0]});
                emin <= least4(e[0], e[1], e[2]);
                with_alpha <= (alpha[0] & alpha[1] & alpha[2]) != 8'd255;
            end
            7'd12: begin
                m1 <= dx1 * dy2;
                m2 <= dx2 * dy1;
                look2 <= look_r;
                for (int i = 0; i < 3; i++) begin
                    by[i]   <= e[i] - emin;
                    s24b[i] <= chosen(look_r[99:97], s24[i], s24a[i]);
                    t24b[i] <= chosen(look_r[99:97], t24[i], t24a[i]);
                end
            end
            7'd13: begin
                area <= 31'(m1) - 31'(m2);
                planes_end <= 7'd40 + (second ? 7'd8 : textured ? 7'd6 : persp ? 7'd4 : 7'd3) + 7'(with_alpha);
                for (int i = 0; i < 3; i++) begin
                    qv[i] <= $signed({1'b0, q24[i], 7'd0} >> by[i]);
                    sv[i] <= textured ? $signed({s24[i][23], s24[i], 7'd0}) >>> by[i] : 32'sd0;
                    tv[i] <= textured ? $signed({t24[i][23], t24[i], 7'd0}) >>> by[i] : 32'sd0;
                    sbv[i] <= $signed({s24b[i][23], s24b[i], 7'd0}) >>> by[i];
                    tbv[i] <= $signed({t24b[i][23], t24b[i], 7'd0}) >>> by[i];
                end
            end
            // A triangle of the other winding has vertices 1 and 2 change places.
            7'd14: begin
                if (area[30]) begin
                    colour[1] <= colour[2];
                    colour[2] <= colour[1];
                    alpha[1]  <= alpha[2];
                    alpha[2]  <= alpha[1];
                    {qv[1], sv[1], tv[1], sbv[1], tbv[1]} <= {qv[2], sv[2], tv[2], sbv[2], tbv[2]};
                    {qv[2], sv[2], tv[2], sbv[2], tbv[2]} <= {qv[1], sv[1], tv[1], sbv[1], tbv[1]};
                    {dx1, dy1} <= {dx2, dy2};
                    {dx2, dy2} <= {dx1, dy1};
                end
                area_abs <= area[30] ? 32'(-area) : 32'(area);
                lod      <= look[31:16];
            end
            7'd15: begin
                zeros_r <= zeros;
                mx <= 15'd8 - 15'(x[0]);
                my <= 15'd8 - 15'(y[0]);
                s3 <= 34'(sv[0]) + 34'(sv[1]) + 34'(sv[2]);
                t3 <= 34'(tv[0]) + 34'(tv[1]) + 34'(tv[2]);
                s3b <= 34'(sbv[0]) + 34'(sbv[1]) + 34'(sbv[2]);
                t3b <= 34'(tbv[0]) + 34'(tbv[1]) + 34'(tbv[2]);
                q3 <= 34'(qv[0]) + 34'(qv[1]) + 34'(qv[2]);
            end
            7'd16: begin
                mantissa <= normal[30:16];
                back     <= 6'd43 - 6'(zeros_r);
                half     <= 68'sd1 <<< (6'd42 - 6'(zeros_r));
            end
            // The reciprocal is there 16 clocks after its mantissa; the planes are timed by that (above).
            7'd43, 7'd44, 7'd45: begin
                if (!textured && !second && step == planes_end) begin
                    done <= 1'b1;
                    step <= 7'd0;
                end
            end
            7'd46: begin
                most <= '0;
                if (fixed && !second && !with_alpha) begin
                    done <= 1'b1;
                    step <= 7'd0;
                end
            end
            7'd47: begin
                if (fixed && !second && with_alpha) begin
                    done <= 1'b1;
                    step <= 7'd0;
                end
            end
            // With a second texture: the first has its MIP word, or needs none, and it is the second's turn. That goes back to
            // clock 46 with `phase` set; or it needs none either (its planes are there by now, or in clock 49 with the alpha's).
            7'd48, 7'd70: begin
                if (!phase && (step[1] || fixed || !textured)) begin
                    lod1 <= lod;
                    lod  <= look2[31:16];
                    if (fixed2) begin
                        if (step[1] || !with_alpha) begin
                            done <= 1'b1;
                            step <= 7'd0;
                        end
                    end else begin
                        phase <= 1'b1;
                        step  <= 7'd46;
                    end
                end
            end
            7'd49: begin
                if (!phase && second && (fixed || !textured) && fixed2) begin
                    done <= 1'b1;
                    step <= 7'd0;
                end
            end
            // The MIP word: gu, gv for the step across, then for the step down.
            7'd52, 7'd54, 7'd56, 7'd58: g <= 69'(prod_before) - 69'(prod);
            default: ;
        endcase
        unique case (step)
            7'd53, 7'd57: gu <= g_abs;
            7'd55, 7'd59: gv <= g_abs;
            default: ;
        endcase
        unique case (step)
            7'd56, 7'd60: begin
                larger  <= (gu > gv) ? gu : gv;
                smaller <= (gu > gv) ? gv : gu;
            end
            7'd57, 7'd61: part <= larger - (larger >> 3);
            7'd58, 7'd62: cand <= part + (smaller >> 1);
            7'd59, 7'd63: best <= (cand > larger) ? cand : larger;
            7'd65: begin
                quarter_any <= quarter_any_c;
                quarter_at  <= quarter_at_c;
            end
            7'd66: begin
                first <= first_c;
                at    <= at_c;
                near  <= near_c;
            end
            7'd67: begin
                below    <= under[3:0];
                sum_part <= 18'({first, 4'd0}) - 18'sd819 + 18'($signed(lod));
            end
            7'd68: sum <= sum_part + 18'(log_table(below));
            7'd69: begin
                if (most == '0)            lod <= 16'h8000;
                else if (sum > 18'sd32767) lod <= 16'h7FFF;
                else if (sum < -18'sd32768) lod <= 16'h8000;
                else                       lod <= sum[15:0];
                if (!second || phase) begin
                    done <= 1'b1;
                    step <= 7'd0;
                end
            end
            default: ;
        endcase

        if ((step == 7'd60 || step == 7'd64) && best > most) most <= best;

        if (start) begin
            tri_raddr <= triangle;
            step      <= 7'd1;
        end

        if (rst) begin
            step <= 7'd0;
            done <= 1'b0;
        end
    end

    // The record as Pass 2B reads it (sim/ref_model/format.hpp, fields 0 to 32).
    always_comb begin
        for (int i = 0; i < 6; i++) record[96 * i +: 96] = plane[i];
        record[32 * 18 +: 32] = textured ? {3'd0, look[69:64], look[8], look[5], look[4], look[3], look[2], look[1], 1'b1, second ? lod1 : lod}
                                         : {10'd0, look[5], look[4], 20'd0};
        record[32 * 19 +: 32] = textured ? look[63:32] : 32'd0;
        record[32 * 20 +: 32] = {8'd0, look[87:72], look[104:103], look[88], look[7], look[12], look[6], look[71:70]};
        record[32 * 21 +: 96] = plane[6];
        record[32 * 24 +: 96] = plane[7];
        record[32 * 27 +: 32] = second ? {3'd0, look2[69:64], look2[8], 2'b00, look2[3], look2[2], look2[1], 1'b1, lod} : 32'd0;
        record[32 * 28 +: 32] = second ? look2[63:32] : 32'd0;
        record[32 * 29 +: 32] = {12'd0, persp && with_alpha, persp, second ? look2[104:103] : 2'd0, look[105], look[102:100],
                                 second ? {1'b1, look2[79:72], look2[88], look2[71:70]} : 12'd0};
        record[32 * 30 +: 96] = plane[8];
    end
endmodule
