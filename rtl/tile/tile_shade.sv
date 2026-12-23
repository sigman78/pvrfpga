// Pass 2B's first half for one tile: for each of its 1,024 pixels, the
// triangle that is visible there (Pass 2A's tag), that triangle's shading
// record, and from it the pixel's values, handed to the pixel pipeline
// (rtl/shade/shade_pipe.sv).
//
// What comes out is sim/ref_model/pipeline.cpp, Shade::tile ("way B"): one
// pass over the tile's pixels in order, whatever triangle each belongs to.
//
// The records. A shading record is 33 words (sim/ref_model/format.hpp: nine
// planes of start, per pixel across and per pixel down; the modes; the
// textures), set up from the triangle's vertices by rtl/tile/tile_attr.sv. As
// in the model the records of the last 16 triangles set up are kept, from
// tile to tile, and the one set up first goes first: RECORDS counts the same
// set-ups as the model.
//
// Looking ahead. The tags are read up to 64 pixels in front of the pixel
// that is being worked on, and a triangle is set up as soon as its first tag
// is seen (X below), so that its record is there, or nearly, when its first
// pixel comes to W. Which triangles count as kept is decided there, at X, in
// the pixels' order: 16 keys. The records themselves have 32 places, taken in
// turn, and a pixel carries its record's place with it. A place is given to
// a new triangle only when no pixel on its way can still mean the record
// that was there: the 16 keys at X name the last 16 places given, so that
// holds while no more than 16 pixels that were the first of their triangle
// are between X and R; A stops sending before that (`span`).
//
// A pixel's value on a plane is start + across * x + down * y, with x and y
// the pixel's screen position: two multiplications a plane, in every
// clock, modulo 2**32. (The model has the start moved to the tile's origin
// first; modulo 2**32 that is the same number.)
//
// A pixel that no triangle covers goes the same way with the background's
// colour and no modes.
//
// The tile's translucent pixels come behind the 1,024: not out of Pass 2A's
// memories but from a queue (rtl/tile/tile_quads.sv), each with its tag and
// depth, straight into T. From there on they are pixels like the others, with
// `over` set as the top bit of their number. While `fr_more` is high the tile
// is not over.
//
// Stages, each with a pixel for a clock. Only W waits (for its record, or
// while the pipeline is full). Before it the pixels collect in a queue, and A
// sends a new one only while that queue has room for all that are on their
// way to it; behind it they go into another queue in front of the pixel
// pipeline, and W lets one go on only while that has room.
//
//   A   the pixel's number goes to Pass 2A's memories
//   B   the memories' words are there (a block RAM's word comes late in the
//       clock: nothing but a register follows it)
//   C   they are in registers: the pixel's tag and depth chosen of the four
//   T   the tag in a register, compared with the 16 keys and with the tag of
//       the pixel in front
//   X   kept or not; if not, a key and a place are its triangle's from here.
//       (The keys T compared with did not have that pixel in front yet, if
//       it was new: X puts that right.)
//   Y   the place of its record, into the queue
//   W   is the record there? The stage that waits
//   R   that record, read
//   M   the multiplications
//   S   the products, in halves of 16 bits
//   V   the halves put together
//   P   the sums: what the pixel pipeline takes, into the queue; and in the four clocks after that
//       the pixel's MIP level (rtl/shade/rast_level.sv) in each of its textures, into the same queue
//   O   out of the queue, and as the pixel pipeline takes it: two lookups in the texture cache at once. They are the two
//       levels of one texture, or one level of each of two; a pixel with two textures of which one is of two levels
//       goes twice, once for each texture
module tile_shade #(
    parameter int unsigned AW = 24
) (
    input  logic                 clk,
    input  logic                 rst,        // synchronous, active high

    input  logic                 start,      // one clock, not while busy
    output logic                 busy,       // until the last pixel has been taken
    input  logic [4:0]           tx,
    input  logic [3:0]           ty,
    input  logic [15:0]          background,
    input  logic                 forget,     // one clock, while not busy: the records kept are no longer valid
    output logic [31:0]          fetches,    // records set up, since reset

    // Pass 2A's memories.
    output logic [4:0]           rd_x,
    output logic [4:0]           rd_y,
    input  logic [11:0]          rd_tag,
    input  logic [15:0]          rd_depth,

    // The translucent pixels.
    input  logic                 fr_valid,
    output logic                 fr_ready,
    input  logic [9:0]           fr_id,
    input  logic                 fr_won,        // goes with the pixel
    input  logic [11:0]          fr_tag,
    input  logic [15:0]          fr_depth,
    input  logic                 fr_more,       // there are some, or some may still come

    // The frame's memories (rtl/tile/tile_load.sv).
    output logic [11:0]          tri_raddr,
    input  logic [43:0]          tri_q,
    output logic [11:0]          vtx_raddr,
    input  logic [31:0]          pos_q,
    input  logic [143:0]         att_q,
    output logic [7:0]           look_raddr,
    input  logic [105:0]         look_q,

    // To the pixel pipeline (what there is of these in shade_pipe.sv is said there).
    output logic                 px_valid,
    input  logic                 px_ready,
    output logic [9:0]           px_id,
    output logic                 px_over,       // translucent
    output logic [2:0]           px_blend,      //   how it goes over what is there: 0 for an opaque one
    output logic [7:0]           px_alpha,      //   its material's alpha; the vertices' and the texel's come to it
    output logic                 px_no_vtx,
    output logic                 px_no_tex,
    output logic [2:0]           px_combine,
    output logic                 px_color_last,
    output logic                 px_textured,
    output logic [7:0]           px_alpha_ref,  //   for the test at the end (rtl/tile/tile_blend.sv): the reference,
    output logic [1:0]           px_func,       //   the depth function,
    output logic                 px_no_write,   //   no depth write,
    output logic                 px_won,        //   and what Pass 2A's depths say
    output logic [15:0]          px_depth,
    output logic [1:0]           px_persp,      //   in perspective: [0] the colour, [1] the vertices' alpha
    output logic [3:0][31:0]     px_color,
    output logic [31:0]          px_s,
    output logic [31:0]          px_t,
    output logic [31:0]          px_q,
    output logic [3:0]           px_level,      // the MIP level,
    output logic [3:0]           px_frac,       //   and the sixteenths from there to the next
    output logic                 px_texture,
    output logic                 px_filter,
    output logic                 px_fog,
    output logic                 px_dither,
    output logic [AW-1:0]        px_tex_base,
    output logic [3:0]           px_tex_nu,
    output logic [3:0]           px_tex_nv,
    output logic [3:0]           px_wrap,
    output logic [1:0]           px_tex_format,
    output logic                 px_two,        // the second lookup: the next level, or the second texture
    output logic [31:0]          px_sb,
    output logic [31:0]          px_tb,
    output logic [3:0]           px_levelb,
    output logic                 px_filterb,
    output logic [AW-1:0]        px_tex_baseb,
    output logic [3:0]           px_tex_nub,
    output logic [3:0]           px_tex_nvb,
    output logic [3:0]           px_wrapb,
    output logic [1:0]           px_tex_formatb,
    output logic                 px_pair,       // it is the second texture
    output logic                 px_first,      // the pixel goes twice: this is the first time, with the first texture,
    output logic                 px_second,     //   and this the second
    output logic [2:0]           px_second_blend,   // how the second texture goes over the first
    output logic [7:0]           px_second_alpha,
    output logic                 px_second_no_vtx,
    output logic                 px_second_no_tex
);
    localparam int unsigned RW     = 32 * 33;       // a record: 33 fields of 32 bits
    localparam int unsigned PLANES = 9;
    // Where a plane is in the record: red, green, blue, S, T, Q; behind the modes the second S and T; behind those of the second the alpha.
    function automatic int unsigned plane_at(input int unsigned i);
        return 32 * (i < 6 ? 3 * i : i < 8 ? 21 + 3 * (i - 6) : 30);
    endfunction
    localparam int unsigned KEPT   = 16;            // keys
    localparam int unsigned PLACES = 32;            // records

    // ---- the records ------------------------------------------------------------------
    logic [RW-1:0]     store [PLACES];
    logic [11:0]       want [PLACES];               // whose record a place is (to be)
    logic [PLACES-1:0] ready;                       // it is there
    logic [4:0]        fill;                        // the place the next new triangle gets; its lower bits: the key
    logic [4:0]        todo;                        // the place whose record is set up next

    logic [11:0]       key [KEPT];
    logic [KEPT-1:0]   there;
    logic [KEPT-1:0]   upper;                       // a key's place is {upper, the key's number}

    logic              su_start, su_done, su_run;
    logic [11:0]       su_triangle;
    logic [RW-1:0]     su_record;

    /* verilator lint_off PINCONNECTEMPTY */
    tile_attr u_attr (
        .clk, .rst,
        .start   (su_start),
        .triangle(su_triangle),
        .busy    (),                        // (`su_run`)
        .done    (su_done),
        .record  (su_record),
        .tri_raddr, .tri_q, .vtx_raddr, .pos_q, .att_q, .look_raddr, .look_q
    );
    /* verilator lint_on PINCONNECTEMPTY */

    always_ff @(posedge clk) if (su_done) store[todo] <= su_record;

    // ---- the stages -----------------------------------------------------------------
    logic        a_valid;          // A: a pixel's number is at the memories
    logic [9:0]  a_id;
    logic [10:0] a_next;           // the next pixel to send; 1024: none

    logic        b_valid;          // B: the memories' word is the pixel's
    logic [9:0]  b_id;

    logic        c_valid;          // C: the memories' registers hold the pixel's
    logic [9:0]  c_id;

    logic        t_valid;          // T: from here a pixel's number has `over` on top, and `won` above that
    logic [11:0] t_id;
    logic [11:0] t_tag;
    logic [15:0] t_depth;

    logic            x_valid;      // X
    logic [11:0]     x_id;
    logic [11:0]     x_tag;
    logic [15:0]     x_depth;
    logic            x_none;       // no triangle covers it
    logic [KEPT-1:0] x_match;      // which key was its triangle's when it was in T
    logic            x_upper;      // and that key's place's upper bit
    logic            x_same;       // its tag is that of the pixel in front

    logic        y_valid;          // Y
    logic [11:0] y_id;
    logic [11:0] y_tag;
    logic [15:0] y_depth;
    logic        y_none, y_new;
    logic [4:0]  y_place;

    logic        f_valid;          // the queue's pixel
    logic [11:0] f_id;
    logic [11:0] f_tag;
    logic [15:0] f_depth;
    logic        f_none, f_new;
    logic [4:0]  f_place;

    logic        w_valid;          // W
    logic [11:0] w_id;
    logic [11:0] w_tag;
    logic [15:0] w_depth;
    logic        w_none, w_new;
    logic [4:0]  w_place;
    logic        w_ok;             // it needs no record, or its record is there

    logic        r_valid;          // R: which record
    logic [11:0] r_id;
    /* verilator lint_off UNUSEDSIGNAL */
    logic [11:0] r_tag;            // (for the assertion below)
    /* verilator lint_on UNUSEDSIGNAL */
    logic [15:0] r_depth;
    logic        r_none, r_new;
    logic [4:0]  r_which;

    logic          m_valid;        // M: the record
    logic [11:0]   m_id;
    logic [15:0]   m_depth;
    logic          m_none;
    /* verilator lint_off UNUSEDSIGNAL */
    logic [RW-1:0] m_rec;
    /* verilator lint_on UNUSEDSIGNAL */

    logic          s_valid;        // S: the products
    logic [11:0]   s_id;
    logic [15:0]   s_depth;
    logic          s_none;
    logic [31:0]   s_start [PLANES];
    logic [25:0]   s_xl [PLANES], s_yl [PLANES];     // the lower 16 bits times x, times y
    logic [15:0]   s_xh [PLANES], s_yh [PLANES];     // the upper 16 bits' products, as far as they count

    logic          v_valid;        // V
    logic [11:0]   v_id;
    logic [15:0]   v_depth;
    logic          v_none;
    logic [31:0]   v_start [PLANES];
    logic [31:0]   v_px [PLANES], v_py [PLANES];
    /* verilator lint_off UNUSEDSIGNAL */
    logic [87:0]   v_modes;
    logic [95:0]   v_modes2;
    /* verilator lint_on UNUSEDSIGNAL */
    /* verilator lint_off UNUSEDSIGNAL */
    logic [87:0]   s_modes;        // fields 18 to 20
    logic [95:0]   s_modes2;       // fields 27 to 29: the second texture
    /* verilator lint_on UNUSEDSIGNAL */

    // T's tag against the keys.
    logic [KEPT-1:0] match;
    logic [3:0]      which;        // X's key, if any
    always_comb begin
        which = 4'd0;
        for (int j = 0; j < KEPT; j++) begin
            match[j] = there[j] && key[j] == t_tag;
            if (x_match[j]) which = 4'(j);
        end
    end
    wire t_none = (t_tag == 12'hFFF);
    // X decides. If the pixel in front (in Y now) was new, it took a key a clock ago: the key it took is no
    // longer what T saw there, and its own triangle is kept now.
    wire [KEPT-1:0] gone    = y_new ? (KEPT'(1) << y_place[3:0]) : '0;
    wire            x_again = y_new && x_same;
    wire            x_new   = x_valid && !x_none && !x_again && (x_match & ~gone) == '0;

    // Pixels that were the first of their triangle, from Y's queue up to R, and whether A may send: with the one in Y and
    // those that can still come out of A, B, C, T and X there are then never more than 16.
    logic [4:0] span;
    logic       span_ok;

    localparam int unsigned QUEUE = 16;     // the queue behind P
    logic [4:0] on_the_way;                 // pixels past W that have not left the queue behind P
    logic       room;                       // on_the_way != QUEUE, in a register of its own
    wire        w_go   = w_ok && room;      // W's pixel goes on
    wire        w_load = !w_valid || w_go;

    // The queue in front of W: pixels with their depth and their record's place.
    localparam int unsigned FRONT = 64;
    logic [6:0]  ahead;                     // pixels sent by A that W has not taken

    /* verilator lint_off PINCONNECTEMPTY */
    fifo_sync #(.WIDTH(12 + 12 + 16 + 2 + 5), .DEPTH(FRONT)) u_front (
        .clk, .rst,
        .in_data  ({y_id, y_tag, y_depth, y_none, y_new, y_place}),
        .in_valid (y_valid),
        .in_ready (),                       // always, by `ahead`
        .out_data ({f_id, f_tag, f_depth, f_none, f_new, f_place}),
        .out_valid(f_valid),
        .out_ready(w_load)
    );
    /* verilator lint_on PINCONNECTEMPTY */

    wire send = !a_next[10] && ahead != 7'(FRONT) && span_ok;

    // The translucent pixels' turn: the 1,024 are all past C. (In a register: it goes a long way. So
    // there must be room for the pixels of the clocks in between.)
    always_ff @(posedge clk)
        fr_ready <= a_next[10] && !a_valid && !b_valid && !start && !rst && ahead <= 7'(FRONT - 4) && span_ok;
    wire   fr_take  = fr_valid && fr_ready;

    // P, and the queue.
    typedef struct packed {
        logic [11:0]     id;
        logic [2:0]      blend;
        logic [7:0]      alpha, alpha_ref;
        logic [1:0]      func;
        logic            no_write;
        logic [15:0]     depth;
        logic [1:0]      persp;
        logic [3:0][31:0] color;       // blue, green, red, the vertices' alpha: as the planes have them
        logic [31:0]     s, t, q;
        logic            texture, filter, fog, dither;
        logic [3:0]      wrap;
        logic [1:0]      tex_format;
        logic [AW-1:0]   tex_base;
        logic [3:0]      tex_nu, tex_nv;
        logic            pair;              // there is a second texture
        logic [31:0]     sb, tb;
        logic            filterb;
        logic [3:0]      wrapb;
        logic [1:0]      tex_formatb;
        logic [AW-1:0]   tex_baseb;
        logic [3:0]      tex_nub, tex_nvb;
        logic [2:0]      second_blend;
        logic [7:0]      second_alpha;
        logic            no_vtx, no_tex, color_last, second_no_vtx, second_no_tex;
        logic [2:0]      combine;
    } pixel_t;

    // What a texture's MIP level at a pixel is.
    typedef struct packed {
        logic            two;               // and the next one counts too
        logic [3:0]      level, frac;
    } level_t;

    logic   p_valid;
    pixel_t p, px;
    logic   q_valid, q_ready;               // px is the queue's first pixel
    level_t q_level, q_levelb;              //   its level in the first texture, and in the second
    logic   q_twice;                        //   it goes twice

    // The pixel's MIP level comes four clocks after P, straight into the queue: the pixel is in it by then, and is offered
    // when it has its level.
    logic [15:0] p_lod;
    logic [3:0]  p_last;                    // the texture's last level, or 0
    logic        p_trilinear;
    logic        p_fixed;                   // fixed MIP level: p_lod is it
    logic [3:0]  l_valid;                   // P's pixel, one to four clocks later
    level_t      l_level, l_levelb;
    logic [15:0] p_lodb;                    // the same for the second texture
    logic [3:0]  p_lastb;
    logic        p_trilinearb, p_fixedb;
    logic [3:0]  l_pair;

    rast_level u_level (
        .clk,
        .q         (p.q),
        .lod_base  (p_lod),
        .fixed     (p_fixed),
        .last_level(p_last),
        .trilinear (p_trilinear),
        .level     (l_level.level),
        .frac      (l_level.frac),
        .two       (l_level.two)
    );
    rast_level u_levelb (
        .clk,
        .q         (p.q),
        .lod_base  (p_lodb),
        .fixed     (p_fixedb),
        .last_level(p_lastb),
        .trilinear (p_trilinearb),
        .level     (l_levelb.level),
        .frac      (l_levelb.frac),
        .two       (l_levelb.two)
    );

    fifo_late #(.EARLY($bits(pixel_t)), .LATE(2 * $bits(level_t) + 1), .DEPTH(QUEUE)) u_queue (
        .clk, .rst,
        .early_data (p),
        .early_valid(p_valid),              // there is room, by `on_the_way`
        .late_data  ({l_pair[3] && (l_level.two || l_levelb.two), l_levelb, l_level}),
        .late_valid (l_valid[3]),
        .out_early  (px),
        .out_late   ({q_twice, q_levelb, q_level}),
        .out_valid  (q_valid),
        .out_ready  (q_ready)
    );

    // O. `again`: the queue's pixel has been here once and goes for the second time. Whether it goes twice comes with it out
    // of the queue: were it worked out here, the queue would wait for it.
    logic again;
    logic o_ready;                                      // a register: what stands behind O does not reach the queue in the same clock
    assign q_ready = o_ready && (!q_twice || again);
    wire  b_second = px.pair && (!q_twice || again);    // the second lookup is in the second texture
    wire level_t o_level  = again    ? q_levelb : q_level;             // of the texture of the one lookup,
    wire  [3:0] o_levelb = b_second ? q_levelb.level : q_level.level; //   and of the other's
    wire  o_pair   = px.pair && !q_twice;

    always_ff @(posedge clk) begin
        if (rst) again <= 1'b0;
        else if (o_ready) again <= q_valid && q_twice && !again;
    end

    // As the pipe takes it (the outputs' names without px_).
    typedef struct packed {
        logic [9:0]        id;
        logic              over, won, no_write, fog, dither, pair, first, second, texture, filter, two, filterb;
        logic              no_vtx, no_tex, color_last, textured, second_no_vtx, second_no_tex;
        logic [2:0]        combine;
        logic [2:0]        blend, second_blend;
        logic [7:0]        alpha, alpha_ref, second_alpha;
        logic [1:0]        func, tex_format, tex_formatb;
        logic [15:0]       depth;
        logic [1:0]        persp;
        logic [3:0][31:0]  color;
        logic [31:0]       q, s, t, sb, tb;
        logic [3:0]        level, wrap, tex_nu, tex_nv, frac, levelb, wrapb, tex_nub, tex_nvb;
        logic [AW-1:0]     tex_base, tex_baseb;
    } visit_t;
    visit_t o;
    always_comb begin
        o.id            = px.id[9:0];
        o.over          = px.id[10];
        o.won           = px.id[11];
        o.blend         = px.blend;
        o.alpha         = px.alpha;
        o.alpha_ref     = px.alpha_ref;
        o.func          = px.func;
        o.no_write      = px.no_write;
        o.depth         = px.depth;
        o.persp         = px.persp;
        o.color         = px.color;
        o.q             = px.q;
        o.fog           = px.fog;
        o.dither        = px.dither;
        o.second_blend  = px.second_blend;
        o.second_alpha  = px.second_alpha;
        o.no_vtx        = px.no_vtx;
        o.no_tex        = px.no_tex;
        o.color_last    = px.color_last;
        o.combine       = px.combine;
        o.textured      = px.texture;
        o.second_no_vtx = px.second_no_vtx;
        o.second_no_tex = px.second_no_tex;
        o.pair          = o_pair;
        o.first         = q_twice && !again;
        o.second        = again;
        // One lookup: the first texture's, or in the second visit the second's.
        o.texture       = px.texture || again;
        o.level         = o_level.level;
        {o.s, o.t}     = again ? {px.sb, px.tb} : {px.s, px.t};
        o.filter        = again ? px.filterb : px.filter;
        o.wrap          = again ? px.wrapb : px.wrap;
        o.tex_format    = again ? px.tex_formatb : px.tex_format;
        o.tex_base      = again ? px.tex_baseb : px.tex_base;
        {o.tex_nu, o.tex_nv}    = again ? {px.tex_nub, px.tex_nvb} : {px.tex_nu, px.tex_nv};
        // The other: the second texture's, or the same texture's next level.
        o.two           = o_pair || o_level.two;
        o.frac          = (!o_pair && o_level.two) ? o_level.frac : 4'd0;
        o.levelb        = o_levelb + 4'(!o_pair);
        {o.sb, o.tb}   = b_second ? {px.sb, px.tb} : {px.s, px.t};
        o.filterb       = b_second ? px.filterb : px.filter;
        o.wrapb         = b_second ? px.wrapb : px.wrap;
        o.tex_formatb   = b_second ? px.tex_formatb : px.tex_format;
        o.tex_baseb     = b_second ? px.tex_baseb : px.tex_base;
        {o.tex_nub, o.tex_nvb}  = b_second ? {px.tex_nub, px.tex_nvb} : {px.tex_nu, px.tex_nv};
    end

    pipe_reg #(.WIDTH($bits(visit_t)), .REGISTER_READY(1'b1)) u_visit (
        .clk, .rst,
        .in_data  (o),
        .in_valid (q_valid),
        .in_ready (o_ready),
        .out_data ({px_id, px_over, px_won, px_no_write, px_fog, px_dither, px_pair, px_first, px_second, px_texture, px_filter,
                    px_two, px_filterb, px_no_vtx, px_no_tex, px_color_last, px_textured, px_second_no_vtx, px_second_no_tex, px_combine,
                    px_blend, px_second_blend, px_alpha, px_alpha_ref, px_second_alpha, px_func, px_tex_format,
                    px_tex_formatb, px_depth, px_persp, px_color, px_q, px_s, px_t, px_sb, px_tb, px_level, px_wrap, px_tex_nu, px_tex_nv,
                    px_frac, px_levelb, px_wrapb, px_tex_nub, px_tex_nvb, px_tex_base, px_tex_baseb}),
        .out_valid(px_valid),
        .out_ready(px_ready)
    );

    // (A pixel that leaves the queue is taken off the count a clock late:
    // the count is then never too low, and "taken" need not get through an
    // adder in the clock it is worked out.)
    logic taken;
    always_ff @(posedge clk) begin
        taken <= q_valid && q_ready && !rst;
        if (rst) begin
            on_the_way <= 5'd0;
            room       <= 1'b1;
        end else begin
            on_the_way <= on_the_way + 5'(w_valid && w_go) - 5'(taken);
            room       <= (on_the_way + 5'(w_valid && w_go) - 5'(taken)) != 5'(QUEUE);
        end
    end

    assign rd_x  = a_id[4:0];
    assign rd_y  = a_id[9:5];

    // The pixel's screen position, in registers of M's own: the tile's
    // column and row come from the sequencer, a long way off.
    logic [9:0] screen_x;
    logic [8:0] screen_y;

    always_ff @(posedge clk) begin
        // A, B, C, T, X, Y: nothing waits here.
        a_valid <= send;
        a_id    <= a_next[9:0];
        if (send) a_next <= a_next + 11'd1;
        b_valid <= a_valid;
        b_id    <= a_id;
        c_valid <= b_valid;
        c_id    <= b_id;
        t_valid <= c_valid || fr_take;
        t_id    <= c_valid ? {2'b00, c_id} : {fr_won, 1'b1, fr_id};
        t_tag   <= c_valid ? rd_tag : fr_tag;
        t_depth <= c_valid ? rd_depth : fr_depth;
        ahead   <= ahead + 7'(send || fr_take) - 7'(f_valid && w_load);
        // X
        x_valid <= t_valid;
        x_id    <= t_id;
        x_tag   <= t_tag;
        x_depth <= t_depth;
        x_none  <= t_none;
        x_match <= match;
        x_upper <= |(match & upper);
        x_same  <= (t_tag == x_tag);
        // Y: a triangle that is not kept takes the oldest key and the next place.
        y_valid <= x_valid;
        y_id    <= x_id;
        y_tag   <= x_tag;
        y_depth <= x_depth;
        y_none  <= x_none;
        y_new   <= x_new;
        y_place <= x_new ? fill : x_again ? y_place : {x_upper, which};
        if (x_new) begin
            key[fill[3:0]]   <= x_tag;
            there[fill[3:0]] <= 1'b1;
            upper[fill[3:0]] <= fill[4];
            want[fill]       <= x_tag;
            fill             <= fill + 5'd1;
            fetches          <= fetches + 32'd1;
        end
        // What X decided, a clock later and from registers: the pixel is in Y, and W does not see it before the next clock.
        if (y_new) ready[y_place] <= 1'b0;
        span    <= span + 5'(y_new) - 5'(r_valid && r_new);
        span_ok <= (span <= 5'd8);
        // W
        if (w_load) begin
            w_valid <= f_valid;
            w_id    <= f_id;
            w_tag   <= f_tag;
            w_depth <= f_depth;
            w_none  <= f_none;
            w_new   <= f_new;
            w_place <= f_place;
            w_ok    <= f_none || ready[f_place];
        end else begin
            w_ok    <= w_none || ready[w_place];
        end
        // R
        r_valid <= w_valid && w_go;
        r_id    <= w_id;
        r_tag   <= w_tag;
        r_depth <= w_depth;
        r_none  <= w_none;
        r_new   <= w_new;
        r_which <= w_place;
        // M
        m_valid <= r_valid;
        m_id    <= r_id;
        screen_x <= {tx, r_id[4:0]};
        screen_y <= {ty, r_id[9:5]};
        m_depth <= r_depth;
        m_none  <= r_none;
        m_rec   <= store[r_which];
        // S
        begin
            s_valid <= m_valid;
            s_id    <= m_id;
            s_depth <= m_depth;
            s_none  <= m_none;
            for (int i = 0; i < PLANES; i++) begin
                s_start[i] <= m_rec[plane_at(i) +: 32];
                s_xl[i]    <= m_rec[plane_at(i) + 32 +: 16] * 26'(screen_x);
                s_xh[i]    <= 16'(m_rec[plane_at(i) + 48 +: 16] * 26'(screen_x));
                s_yl[i]    <= m_rec[plane_at(i) + 64 +: 16] * 26'(screen_y);
                s_yh[i]    <= 16'(m_rec[plane_at(i) + 80 +: 16] * 26'(screen_y));
            end
            s_modes  <= m_rec[32 * 18 +: 88];
            s_modes2 <= m_rec[32 * 27 +: 96];
        end
        // V
        v_valid <= s_valid;
        v_id    <= s_id;
        v_depth <= s_depth;
        v_none  <= s_none;
        v_modes <= s_modes;
        v_modes2 <= s_modes2;
        for (int i = 0; i < PLANES; i++) begin
            v_start[i] <= s_start[i];
            v_px[i]    <= 32'(s_xl[i]) + {s_xh[i], 16'd0};
            v_py[i]    <= 32'(s_yl[i]) + {s_yh[i], 16'd0};
        end
        // P
        begin
            logic [31:0] value [PLANES];
            for (int i = 0; i < PLANES; i++) value[i] = v_start[i] + v_px[i] + v_py[i];
            p_valid <= v_valid;
            p.id    <= v_id;
            p.depth <= v_depth;
            p.blend <= v_id[10] ? {v_modes[69], v_modes[65:64]} : 3'd0;
            p.alpha <= v_modes[79:72];
            p.alpha_ref <= v_modes[87:80];
            p.func      <= v_modes[67:66];
            p.no_write  <= v_modes[68];
            if (v_none) begin
                p.color   <= {32'd255 << 16, 8'd0, background[15:11], background[15:13], 16'd0, 8'd0, background[10:5], background[10:9], 16'd0,
                              8'd0, background[4:0], background[4:2], 16'd0};
                p.persp   <= 2'b00;
                p.texture <= 1'b0;
                p.fog     <= 1'b0;
                p.dither  <= 1'b0;
            end else begin
                p.color   <= {value[8], value[0], value[1], value[2]};
                p.persp   <= v_modes2[64 + 18 +: 2];
                p.texture <= v_modes[16];
                p.fog     <= v_modes[20];
                p.dither  <= v_modes[21];
            end
            p.s          <= value[3];
            p.t          <= value[4];
            p.q          <= value[5];
            p_lod        <= v_modes[15:0];
            p_fixed      <= !v_modes[18];
            p.filter     <= v_modes[17];
            p_last       <= !v_modes[22] ? 4'd0 : (v_modes[56 +: 4] > v_modes[60 +: 4]) ? v_modes[56 +: 4] : v_modes[60 +: 4];
            p_trilinear  <= v_modes[19] && v_modes[16] && !v_none;     // (with p_last 0 there is no second level)
            p.wrap       <= v_modes[26:23];
            p.tex_format <= v_modes[28:27];
            p.tex_base   <= v_modes[32 +: AW];
            p.tex_nu     <= v_modes[56 +: 4];
            p.tex_nv     <= v_modes[60 +: 4];
            // The second texture: fields 27 and 28 are as 18 and 19.
            p.pair         <= v_modes2[64 + 11] && !v_none;
            p.sb           <= value[6];
            p.tb           <= value[7];
            p_lodb         <= v_modes2[15:0];
            p_fixedb       <= !v_modes2[18];
            p.filterb      <= v_modes2[17];
            p_lastb        <= !v_modes2[22] ? 4'd0 : (v_modes2[56 +: 4] > v_modes2[60 +: 4]) ? v_modes2[56 +: 4] : v_modes2[60 +: 4];
            p_trilinearb   <= v_modes2[19];
            p.wrapb        <= v_modes2[26:23];
            p.tex_formatb  <= v_modes2[28:27];
            p.tex_baseb    <= v_modes2[32 +: AW];
            p.tex_nub      <= v_modes2[56 +: 4];
            p.tex_nvb      <= v_modes2[60 +: 4];
            p.second_blend <= v_modes2[64 +: 3];
            p.second_alpha <= v_modes2[64 + 3 +: 8];
            // The alpha, and how colours and alphas are combined.
            p.no_tex        <= v_modes[70];
            p.no_vtx        <= v_modes[71];
            p.combine       <= v_modes2[64 + 12 +: 3];
            p.color_last    <= v_modes2[64 + 15];
            p.second_no_tex <= v_modes2[64 + 16];
            p.second_no_vtx <= v_modes2[64 + 17];
        end

        l_valid <= {l_valid[2:0], p_valid};
        l_pair  <= {l_pair[2:0], p.pair};

        // The set-ups, in the order the places were given.
        su_start <= 1'b0;
        if (!su_run && todo != fill) begin
            su_start    <= 1'b1;
            su_triangle <= want[todo];
            su_run      <= 1'b1;
        end
        if (su_done) begin
            ready[todo] <= 1'b1;
            todo        <= todo + 5'd1;
            su_run      <= 1'b0;
        end

        if (start) a_next <= 11'd0;

        if (forget) there <= '0;

        if (rst) begin
            a_valid   <= 1'b0;
            a_next    <= 11'd1024;
            ahead     <= 7'd0;
            b_valid   <= 1'b0;
            c_valid   <= 1'b0;
            t_valid   <= 1'b0;
            x_valid   <= 1'b0;
            y_valid   <= 1'b0;
            y_new     <= 1'b0;
            w_valid   <= 1'b0;
            r_valid   <= 1'b0;
            r_new     <= 1'b0;
            m_valid   <= 1'b0;
            s_valid   <= 1'b0;
            v_valid   <= 1'b0;
            p_valid   <= 1'b0;
            l_valid   <= '0;
            there     <= '0;
            ready     <= '0;
            fill      <= 5'd0;
            todo      <= 5'd0;
            span      <= 5'd0;
            span_ok   <= 1'b0;
            su_start  <= 1'b0;
            su_run    <= 1'b0;
            fetches   <= 32'd0;
        end
    end

    assign busy = !a_next[10] || fr_more || (ahead != 7'd0) || w_valid || r_valid || m_valid || s_valid || v_valid || p_valid || px_valid || taken
                  || (on_the_way != 5'd0) || (todo != fill) || su_run;
`ifndef SYNTHESIS
    always_ff @(posedge clk) begin
        if (!rst) begin
            assert (!(r_valid && !r_none && !(ready[r_which] && want[r_which] == r_tag)))
                else $error("tile_shade: a pixel reads a record that is not its triangle's");
            assert (!(su_done && r_valid && !r_none && r_which == todo))
                else $error("tile_shade: a record written while a pixel reads it");
            assert (!(c_valid && fr_take))
                else $error("tile_shade: a translucent pixel before the tile's own are through");
            assert (ahead <= 7'(FRONT))
                else $error("tile_shade: more pixels in front of W than the queue holds");
            assert (6'(span) + 6'(y_new) <= 6'd16)
                else $error("tile_shade: more new triangles on the way than places to spare");
        end
    end
`endif
endmodule
