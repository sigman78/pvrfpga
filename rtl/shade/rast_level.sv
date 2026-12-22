// Which of a texture's MIP levels a pixel is drawn from, and whether a second one
// counts: for a new pixel in every clock, four clocks later.
//
// A texture drawn small is drawn from a smaller MIP level of itself
// ("MIP level": level 1 is half as wide, level 2 a quarter), the one whose
// texels are about a pixel large on the screen. How many texels a pixel
// covers goes with 1 / Q**2 across a triangle (Q is 1/w, see rast_persp.sv), so the level is minus twice
// the log2 of Q, plus a number for the whole triangle (`lod_base`). And log2 of Q is nearly there: with n, the
// number of zero bits above Q's first 1, 31 - n is its whole part, and the
// bits below that 1 are close to its fraction. In sixteenths of a level:
//
//   clock 1       n
//   clock 2       the 5 bits below Q's first 1
//   clock 3       32 * n less those; or 0, if the material names the level and the distance has no say
//   clock 4       plus `lod_base`; behind that register the whole levels of it, but at least 0 and at most `last_level`
//
// `frac` is how far the pixel is from its own level towards the next, the
// sixteenths that the whole levels leave over; 0 where there is no next level
// (at the last one, and below level 0).
//
// Trilinear is a blend of two levels, the pixel's own and the next, and costs the pixel a second visit to the texture unit
// (shade_pipe.sv). With `frac` 0 the next one has no weight, and the visit is left out: `two` says whether it is needed. This is why
// the level is worked out here, in front of the queue to the pixel pipeline, and not beside the division: the pipeline must
// know it before it takes the pixel. (About half of the trilinear pixels of a frame are such:
// docs/hist/2026-12-22-second-level.md.)
module rast_level (
    input  logic        clk,

    input  logic [31:0] q,          // not signed; 0 is taken as 1
    input  logic [15:0] lod_base,   // signed, sixteenths of a level: the level where Q is 2**31
    input  logic        named,      // `lod_base` is the level, sixteen times, whatever Q is
    input  logic [3:0]  last_level, // the last level there is; 0: there are no further MIP levels
    input  logic        trilinear,  // the pixel wants a blend of two levels

    output logic [3:0]  level,      // four clocks later: 0 .. last_level
    output logic [3:0]  frac,       // sixteenths of the way to the next level
    output logic        two         // `trilinear`, and the next level counts
);
    logic [4:0]  zeros;
    leading_zeros u_zeros (.x(q), .n(zeros));

    // [k]: k clocks after the input.
    logic [4:0]  n_1, n_2;
    logic [31:0] q_1;
    logic [4:0]  below_2;
    /* verilator lint_off UNUSEDSIGNAL */
    wire  [31:0] q_shifted = q_1 << n_1;
    /* verilator lint_on UNUSEDSIGNAL */
    logic signed [10:0] far_3;      // -31 .. 992
    logic signed [16:0] lod_4;
    logic [15:0] base_1, base_2, base_3;
    logic [3:0]  last_1, last_2, last_3, last_4;
    logic        tri_1, tri_2, tri_3, tri_4;
    logic        named_1, named_2;

    always_ff @(posedge clk) begin
        n_1     <= zeros;
        q_1     <= q;
        n_2     <= n_1;
        below_2 <= q_shifted[30:26];
        far_3   <= named_2 ? 11'sd0 : $signed({1'b0, n_2, 5'd0}) - $signed({6'd0, below_2});
        lod_4   <= $signed({base_3[15], base_3}) + 17'(far_3);

        {base_3, base_2, base_1}         <= {base_2, base_1, lod_base};
        {last_4, last_3, last_2, last_1} <= {last_3, last_2, last_1, last_level};
        {tri_4, tri_3, tri_2, tri_1}     <= {tri_3, tri_2, tri_1, trilinear};
        {named_2, named_1}               <= {named_1, named};
    end

    wire below0 = lod_4[16];
    wire at_end = lod_4[15:4] >= 12'(last_4);       // the last level, or beyond it

    assign level = below0 ? 4'd0 : at_end ? last_4 : lod_4[7:4];
    assign frac  = (below0 || at_end) ? 4'd0 : lod_4[3:0];
    assign two   = tri_4 && frac != 4'd0;

`ifdef FORMAL
    // What is proved, for every input: the same as said in one go, with Q's zeros counted bit by bit; and
    // where a second level counts there is one.
    logic [4:0] f_n;
    always_comb begin
        f_n = 5'd31;
        for (int i = 1; i < 32; i++) if (q[i]) f_n = 5'(31 - i);
    end
    /* verilator lint_off UNUSEDSIGNAL */
    wire [31:0]        f_up  = q << f_n;
    /* verilator lint_on UNUSEDSIGNAL */
    wire signed [17:0] f_lod = 18'($signed(lod_base)) + (named ? 18'd0 : 18'(32 * int'(f_n)) - 18'(f_up[30:26]));
    wire signed [17:0] f_whole = f_lod >>> 4;

    logic [3:0] f_level [4], f_frac [4], f_last [4];
    logic       f_two [4];
    /* verilator lint_off PROCASSINIT */
    logic [2:0] f_clocks = '0;      // clocks so far, stops at 4
    /* verilator lint_on PROCASSINIT */
    always_ff @(posedge clk) begin
        if (f_clocks != 3'd4) f_clocks <= f_clocks + 3'd1;
        f_level[0] <= (f_lod < 0) ? 4'd0 : (f_whole >= 18'(last_level)) ? last_level : f_whole[3:0];
        f_frac[0]  <= (f_lod < 0 || f_whole >= 18'(last_level)) ? 4'd0 : f_lod[3:0];
        f_two[0]   <= trilinear && f_lod >= 0 && f_whole < 18'(last_level) && f_lod[3:0] != 4'd0;
        f_last[0]  <= last_level;
        for (int k = 1; k < 4; k++) begin
            f_level[k] <= f_level[k-1];
            f_frac[k]  <= f_frac[k-1];
            f_two[k]   <= f_two[k-1];
            f_last[k]  <= f_last[k-1];
        end
        if (f_clocks == 3'd4) begin
            assert (level == f_level[3] && frac == f_frac[3] && two == f_two[3]);
            assert (level <= f_last[3] && (!two || level < f_last[3]));
            cover (two && level == 4'd7);
            if ($past(named, 4) && !$past(lod_base[15], 4) && $past(lod_base[15:4], 4) < 12'(f_last[3]))
                assert (level == $past(lod_base[7:4], 4));
            cover (!two && tri_4 && level == 4'd3 && last_4 == 4'd8);
        end
    end
`endif
endmodule
