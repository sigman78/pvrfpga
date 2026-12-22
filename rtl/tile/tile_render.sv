// The tile renderer: a frame of triangles from the memory into a
// framebuffer, tile by tile.
//
//   load     tile_load     the frame's vertices, triangles, materials and
//                          tile lists out of the memory into block RAM
//   then for each of the 300 tiles of 32 x 32 pixels:
//   Pass 2A  tile_hsr      which triangle is visible at each pixel; a
//            tile_setup    triangle is set up from its vertices
//   Pass 2B  tile_shade    each pixel's values from its triangle's planes,
//            tile_attr     which are set up from its vertices when it is seen
//            shade_pipe    to be visible; the pixel's colour from them
//            rast_cache    (textures through a cache) into a memory of the
//                          tile's 1,024 colours
//   Pass 2C  (here)        that memory to the framebuffer, a row of 32 words
//                          at a time
//
// The three passes are at three tiles at once: Pass 2A at the tile after the
// one Pass 2B shades (two sets of depth and tag memories, and Pass 2B's own
// copy of positions and triangles), Pass 2C at the one before (two memories
// of colours).
//
// What is drawn is sim/ref_model/ (`pvr_ref`); sim/verilator/tb_render.cpp
// holds this to it, frame for frame.
//
// In the memory (word addresses):
//
//   FRAME_BASE          the frame: vertices, triangles, materials, tile
//                       lists (sim/ref_model/indexed.hpp says how)
//   FB_BASE    + STRIDE * y + x    the image
//
// Registers (32 bits; offsets from this target's address):
//
//   00  CTRL        write bit 0: draw a frame; bit 1: forget the textures kept
//                   (they have changed in the memory). read bit 0: busy
//   04  TRIANGLES   read only: how many the frame loaded last has
//   08  FRAME_BASE
//   14  FB_BASE
//   18  BACKGROUND  the colour where no triangle is
//   1C  FOG_COLOR
//   20  FOG_TABLE   write only: [13:8] an entry, [7:0] the amount of fog there
//   24  CLOCKS      read only, of the last frame: clocks it took,
//   28  LOAD_CLOCKS   of them the load,
//   2C  TILE_CLOCKS   and the longest tile (from the tile before leaving
//                     Pass 2B to its own leaving)
//   30  PASSED      read only, since reset: list entries passed over because
//                   they name no triangle of the frame
//   34  QUADS       read only, since reset: quads visited by Pass 2A,
//   38  RECORDS       triangles set up for shading by Pass 2B,
//   3C  TEX_BLOCKS    blocks of texture fetched
//   40  OVER        read only, of the last frame: tiles that took more than
//                   BUDGET clocks
//   44  TARGET      [8] render to texture: 2^[3:0] pixels wide
//                   and 2^[7:4] high (each up to 256), at FB_BASE, in a
//                   texture's order (the two coordinates' bits taking turns
//                   for as many as the shorter side has, the longer side's
//                   others above). Only the tiles it covers are drawn.
//   48  ID          read only: [31:16] 0x5056 ("PV"), [15:0] which form of
//                   the frame this renderer reads (indexed.hpp, FRAME_FORMAT)
//
// Translucent triangles (a bit of their list entries) are not drawn.
module tile_render #(
    parameter int unsigned AW          = 24,
    parameter int unsigned LIST_AW     = 14,     // the tiles' lists have 2**LIST_AW entries in all
    parameter int unsigned STRIDE_BITS = 10,     // the image's lines are 2**STRIDE_BITS words apart
    parameter int unsigned CACHE_SETS  = 9,      // the texture cache keeps 2**CACHE_SETS blocks of 64 words
    parameter int unsigned BUDGET      = 5600    // clocks a tile at 60 frames a second
) (
    input  logic          clk,
    input  logic          rst,        // synchronous, active high

    input  logic          bus_valid,
    input  logic          bus_write,
    input  logic [7:0]    bus_addr,
    /* verilator lint_off UNUSEDSIGNAL */
    input  logic [31:0]   bus_wdata,
    /* verilator lint_on UNUSEDSIGNAL */
    output logic          bus_ready,
    output logic [31:0]   bus_rdata,

    output logic          busy,

    // The memory: the passes' port,
    output logic          req_valid,
    input  logic          req_ready,
    output logic          req_write,
    output logic [AW-1:0] req_addr,
    output logic [15:0]   req_wdata,
    input  logic          rsp_valid,
    input  logic [15:0]   rsp_rdata,

    // and the texture cache's (reads only). Both get their answers on the
    // same data wires.
    output logic          tex_req_valid,
    input  logic          tex_req_ready,
    output logic [AW-1:0] tex_req_addr,
    input  logic          tex_rsp_valid,
    input  logic [15:0]   tex_rsp_rdata,

    // and Pass 2C's (writes only): it writes a tile to the framebuffer while
    // the passes are at the next.
    output logic          fl_req_valid,
    input  logic          fl_req_ready,
    output logic [AW-1:0] fl_req_addr,
    output logic [15:0]   fl_req_wdata
);
    localparam int unsigned BLOCK = 6;
    localparam logic [15:0] FRAME_FORMAT = 16'd1;

    // ---- registers ------------------------------------------------------------------
    logic [12:0]   triangles;
    logic [AW-1:0] frame_base, fb_base;
    logic [15:0]   background, fog_color;
    logic          target_on;
    logic [3:0]    target_nu, target_nv;
    logic [31:0]   clocks, load_clocks, tile_clocks, over;
    logic [31:0]   frame_timer, tile_timer;
    logic [15:0]   passed;
    logic [31:0]   quads, records, tex_blocks;

    // What a write sets off goes through a register first: the bus's address
    // decode is late in its clock.
    wire  write = bus_valid && bus_write;
    logic go, flush, fog_we;
    logic [5:0] fog_at;
    logic [7:0] fog_value;
    always_ff @(posedge clk) begin
        go        <= write && bus_addr == 8'h00 && bus_wdata[0] && !busy && !rst;
        flush     <= write && bus_addr == 8'h00 && bus_wdata[1] && !busy && !rst;
        fog_we    <= write && bus_addr == 8'h20 && !busy && !rst;
        fog_at    <= bus_wdata[13:8];
        fog_value <= bus_wdata[7:0];
    end

    assign bus_ready = bus_valid;

    always_comb begin
        unique case (bus_addr)
            8'h00:   bus_rdata = {31'd0, busy};
            8'h04:   bus_rdata = 32'(triangles);
            8'h08:   bus_rdata = 32'(frame_base);
            8'h14:   bus_rdata = 32'(fb_base);
            8'h18:   bus_rdata = 32'(background);
            8'h1C:   bus_rdata = 32'(fog_color);
            8'h24:   bus_rdata = clocks;
            8'h28:   bus_rdata = load_clocks;
            8'h2C:   bus_rdata = tile_clocks;
            8'h30:   bus_rdata = 32'(passed);
            8'h34:   bus_rdata = quads;
            8'h38:   bus_rdata = records;
            8'h3C:   bus_rdata = tex_blocks;
            8'h40:   bus_rdata = over;
            8'h44:   bus_rdata = 32'({target_on, target_nv, target_nu});
            8'h48:   bus_rdata = {16'h5056, FRAME_FORMAT};
            default: bus_rdata = 32'd0;
        endcase
    end

    always_ff @(posedge clk) begin
        if (write && !busy) begin
            unique case (bus_addr)
                8'h08:   frame_base <= bus_wdata[AW-1:0];
                8'h14:   fb_base    <= bus_wdata[AW-1:0];
                8'h18:   background <= bus_wdata[15:0];
                8'h1C:   fog_color  <= bus_wdata[15:0];
                8'h44:   {target_on, target_nv, target_nu} <= bus_wdata[8:0];
                default: ;
            endcase
        end
        if (rst) begin
            target_on  <= 1'b0;
            frame_base <= AW'('h200000);
            fb_base    <= '0;
            background <= 16'd0;
            fog_color  <= 16'd0;
        end
    end

    // ---- the frame ------------------------------------------------------------------
    typedef enum logic [1:0] {S_IDLE, S_LOAD, S_TILES} state_t;
    state_t state;
    // Pass 2A's tiles, one after the other: where the tile's list is, the
    // pass, and then the wait until Pass 2B takes the tile.
    typedef enum logic [2:0] {A_IDLE, A_COUNT, A_HERE, A_STOP, A_LIST, A_HSR, A_WAIT, A_READY} a_state_t;
    a_state_t a_state;
    // Pass 2B's: the wait for a tile from Pass 2A, the pass, its colours to Pass 2C.
    typedef enum logic [2:0] {B_IDLE, B_TAKE, B_WAIT, B_FLUSH, B_NEXT, B_LAST} b_state_t;
    b_state_t b_state;

    logic [4:0] tx, b_tx;          // Pass 2A's tile, and Pass 2B's
    logic [3:0] ty, b_ty;
    logic [8:0] tile;
    logic       set;               // the set of depth and tag memories Pass 2A fills
    logic       b_last;            // Pass 2B's tile is the frame's last

    logic load_start, load_busy;
    logic hsr_start, hsr_busy;
    logic sh_start, sh_busy;
    logic pipe_busy;
    logic [10:0] written;          // pixels of the tile that have their colour
    logic        flushing;

    assign busy = (state != S_IDLE) || go;

    // The memory's answers, through a register: whose answer it is comes out
    // of the arbiter late in the clock.
    logic        ans_valid, tex_ans_valid;
    logic [15:0] ans_rdata;
    always_ff @(posedge clk) begin
        ans_valid     <= rsp_valid && !rst;
        tex_ans_valid <= tex_rsp_valid && !rst;
        ans_rdata     <= rsp_rdata;
    end
    /* verilator lint_off UNUSEDSIGNAL */
    wire [15:0] unused_tex_rdata = tex_rsp_rdata;    // the same wires as rsp_rdata
    /* verilator lint_on UNUSEDSIGNAL */

    // The passes' memory requests, before the register stage (see below).
    logic          mux_valid, mux_ready, mux_write;
    logic [AW-1:0] mux_addr;
    logic [15:0]   mux_wdata;

    // ---- the load ---------------------------------------------------------------------
    logic               load_req_valid;
    logic [AW-1:0]      load_req_addr;
    logic [LIST_AW:0]   first, stop;         // the tile's list among the entries
    logic [8:0]         off_raddr;
    logic [15:0]        off_q;
    logic [LIST_AW-1:0] list_raddr;
    logic [12:0]        list_q;
    logic [11:0]        tri_raddr, pos_raddr;
    logic [43:0]        tri_q;
    logic [43:0]        pos_q;
    logic [95:0]        att_q;
    logic [7:0]         mat_raddr, look_raddr;
    logic [20:0]        mat_q;
    logic [67:0]        look_q;
    // Pass 2B's own copies of the triangles and of a vertex's place.
    logic [11:0]        sh_tri_raddr, sh_vtx_raddr;
    logic [43:0]        sh_tri_q;
    logic [31:0]        sh_pos_q;

    wire in_load  = (state == S_LOAD);

    tile_load #(.AW(AW), .LIST_AW(LIST_AW)) u_load (
        .clk, .rst,
        .start     (load_start),
        .busy      (load_busy),
        .frame_base(frame_base),
        .triangles (triangles),
        .pos_raddr, .pos_q, .att_raddr(sh_vtx_raddr), .att_q, .att_pos_q(sh_pos_q),
        .tri_raddr, .tri_q, .tri2_raddr(sh_tri_raddr), .tri2_q(sh_tri_q), .mat_raddr, .mat_q,
        .look_raddr, .look_q, .off_raddr, .off_q, .list_raddr, .list_q,
        .req_valid (load_req_valid),
        .req_ready (mux_ready && in_load),
        .req_addr  (load_req_addr),
        .rsp_valid (ans_valid && in_load),
        .rsp_rdata (ans_rdata)
    );

    // A tile's list is from its offset to the next tile's; neither is taken
    // beyond the entries there are, nor the end before the start.
    assign off_raddr = (a_state == A_HERE) ? tile + 9'd1 : tile;
    // (The memory's word goes into a register before anything is done with it.)
    logic [15:0]     off_r;
    wire [LIST_AW:0] off_c = (off_r > 16'd1 << LIST_AW) ? (LIST_AW + 1)'(1) << LIST_AW : off_r[LIST_AW:0];

    // ---- Pass 2A --------------------------------------------------------------------
    logic [4:0]         rd_x, rd_y;
    logic [11:0]        rd_tag;
    logic [15:0]        rd_depth;

    tile_hsr #(.LIST_AW(LIST_AW)) u_hsr (
        .clk, .rst,
        .start    (hsr_start),
        .busy     (hsr_busy),
        .tx, .ty, .set,
        .first, .stop,
        .triangles(triangles),
        .rd_x, .rd_y, .rd_tag, .rd_depth,
        .quads    (quads),
        .passed   (passed),
        .list_raddr, .list_q, .tri_raddr, .tri_q, .pos_raddr, .pos_q,
        .mat_raddr, .mat_q
    );

    // ---- Pass 2B --------------------------------------------------------------------
    logic               px_valid, px_ready;
    logic [9:0]         px_id;
    logic [1:0]         px_x, px_y;
    logic [15:0]        px_depth;
    logic [2:0][9:0]    px_rgb;
    logic [31:0]        px_s, px_t, px_q;
    logic [15:0]        px_lod;
    logic               px_texture, px_filter, px_mip, px_trilinear, px_fog, px_dither, px_tex_levels;
    logic [3:0]         px_wrap;
    logic [AW-1:0]      px_tex_base;
    logic [3:0]         px_tex_nu, px_tex_nv;

    tile_shade #(.AW(AW)) u_shade (
        .clk, .rst,
        .start     (sh_start),
        .busy      (sh_busy),
        .tx(b_tx), .ty(b_ty),
        .background(background),
        .forget    (go),
        .fetches   (records),
        .rd_x, .rd_y, .rd_tag, .rd_depth,
        .tri_raddr(sh_tri_raddr), .tri_q(sh_tri_q), .vtx_raddr(sh_vtx_raddr), .pos_q(sh_pos_q), .att_q, .look_raddr, .look_q,
        .px_valid, .px_ready, .px_id, .px_x, .px_y, .px_depth, .px_rgb, .px_s, .px_t, .px_q, .px_lod,
        .px_texture, .px_filter, .px_mip, .px_trilinear, .px_fog, .px_dither, .px_tex_base, .px_tex_nu, .px_tex_nv,
        .px_tex_levels, .px_wrap
    );

    logic                     out_valid;
    logic [9:0]               out_id;
    logic [15:0]              out_color;
    logic                     lk_valid, lk_hit, lk_miss, cache_busy;
    logic [3:0]               lk_need;
    logic [3:0][AW-BLOCK-1:0] lk_block;
    logic [3:0][BLOCK-3:0]    lk_word;
    logic [3:0][15:0]         lk_data;

    shade_pipe #(.AW(AW), .IW(10), .BLOCK(BLOCK)) u_pipe (
        .clk, .rst,
        .fog_color    (fog_color),
        .fog_we       (fog_we),
        .fog_at       (fog_at),
        .fog_value    (fog_value),
        .in_valid     (px_valid),
        .in_ready     (px_ready),
        .in_id        (px_id),
        .in_x         (px_x),
        .in_y         (px_y),
        .in_depth     (px_depth),
        .in_rgb       (px_rgb),
        .in_s         (px_s),
        .in_t         (px_t),
        .in_q         (px_q),
        .in_lod       (px_lod),
        .in_texture   (px_texture),
        .in_filter    (px_filter),
        .in_mip       (px_mip),
        .in_trilinear       (px_trilinear),
        .in_trilinear_only  (1'b1),
        .in_fog       (px_fog),
        .in_dither    (px_dither),
        .in_tex_base  (px_tex_base),
        .in_tex_nu    (px_tex_nu),
        .in_tex_nv    (px_tex_nv),
        .in_tex_levels(px_tex_levels),
        .in_wrap    (px_wrap),
        .out_valid, .out_id, .out_color,
        .busy         (pipe_busy),
        .lk_valid, .lk_need, .lk_block, .lk_word, .lk_hit, .lk_data, .lk_miss, .cache_busy
    );

    logic          cache_req_valid, cache_req_ready;
    logic [AW-1:0] cache_req_addr;

    pipe_reg #(.WIDTH(AW), .REGISTER_READY(1'b1)) u_tex_pipe (
        .clk, .rst,
        .in_data  (cache_req_addr),
        .in_valid (cache_req_valid),
        .in_ready (cache_req_ready),
        .out_data (tex_req_addr),
        .out_valid(tex_req_valid),
        .out_ready(tex_req_ready)
    );

    /* verilator lint_off PINCONNECTEMPTY */
    rast_cache #(.AW(AW), .BLOCK(BLOCK), .SETS(CACHE_SETS)) u_cache (
        .clk, .rst,
        .flush    (flush),
        .busy     (cache_busy),
        .fetches  (tex_blocks),
        .fetched  (),
        .lk_valid, .lk_need, .lk_block, .lk_word, .lk_hit, .lk_data, .lk_miss,
        .req_valid(cache_req_valid),
        .req_ready(cache_req_ready),
        .req_addr (cache_req_addr),
        .rsp_valid(tex_ans_valid),
        .rsp_rdata(ans_rdata)
    );
    /* verilator lint_on PINCONNECTEMPTY */

    // ---- the tiles' colours, and Pass 2C ---------------------------------------------
    // Two tiles of colours: Pass 2B fills one while Pass 2C writes the other
    // to the framebuffer, 32 runs of 32 words, through a memory port of its
    // own. A tile's flush starts when its last pixel is in and the flush of
    // the tile before is done; the passes go on to the next tile at once.
    logic [15:0] colours [2048];
    logic [15:0] colour_q;
    logic [15:0] colour_1;
    logic        fill_half;        // the half Pass 2B fills
    logic        fl_start;         // one clock: flush the half just filled, the tile at b_tx, b_ty
    logic        fl_run, fl_half;
    // The last tile across and down: of the screen, or of the render target.
    // (In registers: they change only between frames.)
    logic [4:0]  last_tx;
    logic [3:0]  last_ty;
    always_ff @(posedge clk) begin
        last_tx <= !target_on ? 5'd19 : (target_nu > 4'd5) ? 5'((8'd1 << (target_nu - 4'd5)) - 8'd1) : 5'd0;
        last_ty <= !target_on ? 4'd14 : (target_nv > 4'd5) ? 4'((8'd1 << (target_nv - 4'd5)) - 8'd1) : 4'd0;
    end
    logic [4:0]  fl_tx;
    logic [3:0]  fl_ty;
    logic [10:0] fl_next;          // the next colour to read
    logic        fl_valid;         // a word is offered to the memory
    logic [AW-1:0] fl_addr;
    logic        fl_ready;
    wire         fl_go = fl_run && (!fl_valid || fl_ready);

    always_ff @(posedge clk) begin
        if (out_valid) colours[{fill_half, out_id}] <= out_color;
        if (fl_go)     colour_1 <= colours[{fl_half, fl_next[9:0]}];
    end

    // Where a colour goes: on the screen line after line, in a texture by
    // the texture's order, and nowhere if it is outside the texture.
    wire [8:0] line   = {fl_ty, fl_next[9:5]};
    wire [9:0] column = {fl_tx, fl_next[4:0]};
    wire [3:0] turns  = (target_nu < target_nv) ? target_nu : target_nv;
    logic [15:0] taking_turns, offset;
    logic [7:0]  longer;
    always_comb begin
        for (int i = 0; i < 8; i++) begin
            taking_turns[2 * i]     = column[i];
            taking_turns[2 * i + 1] = line[i];
        end
        longer = (column[7:0] | line[7:0]) >> turns;
        offset = (taking_turns & ~(16'hFFFF << (2 * turns))) | (16'(longer) << (2 * turns));
    end
    wire in_target = (column >> target_nu) == '0 && (line >> target_nv) == '0;

    logic                     s1_valid;         // a stage between: the offset, then the address
    logic [9+STRIDE_BITS-1:0] s1_offset;

    always_ff @(posedge clk) begin
        if (fl_go) begin
            s1_valid <= !fl_next[10] && (!target_on || in_target);
            s1_offset <= target_on ? (9 + STRIDE_BITS)'(offset) : {line, STRIDE_BITS'(0)} + (9 + STRIDE_BITS)'(column);
            if (!fl_next[10]) fl_next <= fl_next + 11'd1;
            fl_valid <= s1_valid;
            fl_addr  <= fb_base + AW'(s1_offset);
            colour_q <= colour_1;
            if (fl_next[10] && !s1_valid) fl_run <= 1'b0;      // the last word has been taken
        end
        if (fl_start) begin
            fl_run  <= 1'b1;
            fl_half <= fill_half;
            fl_tx   <= b_tx;
            fl_ty   <= b_ty;
            fl_next <= 11'd0;
        end
        if (rst) begin
            fl_run   <= 1'b0;
            fl_valid <= 1'b0;
            s1_valid <= 1'b0;
        end
    end

    pipe_reg #(.WIDTH(AW + 16), .REGISTER_READY(1'b1)) u_fl_pipe (
        .clk, .rst,
        .in_data  ({fl_addr, colour_q}),
        .in_valid (fl_valid),
        .in_ready (fl_ready),
        .out_data ({fl_req_addr, fl_req_wdata}),
        .out_valid(fl_req_valid),
        .out_ready(fl_req_ready)
    );

    assign flushing = fl_start || fl_run || s1_valid || fl_valid || fl_req_valid;

    // ---- the memory port: whose turn it is ---------------------------------------------
    // The passes' requests go through a register stage (both ways) before
    // they leave: the arbiter's "ready" depends on the other users' requests,
    // and would otherwise come back into each pass's state machine within
    // the clock.
    pipe_reg #(.WIDTH(1 + AW + 16), .REGISTER_READY(1'b1)) u_req_pipe (
        .clk, .rst,
        .in_data  ({mux_write, mux_addr, mux_wdata}),
        .in_valid (mux_valid),
        .in_ready (mux_ready),
        .out_data ({req_write, req_addr, req_wdata}),
        .out_valid(req_valid),
        .out_ready(req_ready)
    );

    always_comb begin
        mux_valid = 1'b0;
        mux_write = 1'b0;
        mux_addr  = load_req_addr;
        mux_wdata = 16'd0;
        if (in_load) mux_valid = load_req_valid;
    end

    // ---- the sequence -----------------------------------------------------------------
    // Pass 2A has a tile ready and Pass 2B is done with the one before: the
    // tile changes hands, and so do the two sets of memories.
    wire hand_over = (a_state == A_READY) && (b_state == B_TAKE);
    wire a_at_last = (tx == last_tx) && (ty == last_ty);

    always_ff @(posedge clk) begin
        load_start <= 1'b0;
        hsr_start  <= 1'b0;
        sh_start  <= 1'b0;
        fl_start  <= 1'b0;
        frame_timer <= frame_timer + 32'd1;
        tile_timer  <= tile_timer + 32'd1;

        if (out_valid) written <= written + 11'd1;

        unique case (state)
            S_IDLE: begin
                if (go) begin
                    load_start  <= 1'b1;
                    frame_timer <= 32'd0;
                    tile_clocks <= 32'd0;
                    over        <= 32'd0;
                    state       <= S_LOAD;
                end
            end
            S_LOAD: begin
                if (!load_start && !load_busy) begin
                    load_clocks <= frame_timer;
                    tile_timer  <= 32'd0;
                    tx         <= 5'd0;
                    ty         <= 4'd0;
                    tile       <= 9'd0;
                    a_state    <= A_COUNT;
                    b_state    <= B_TAKE;
                    state      <= S_TILES;
                end
            end
            default: ;
        endcase

        unique case (a_state)
            A_IDLE:  ;
            A_COUNT: a_state <= A_HERE;    // where the tile's list starts is asked for
            A_HERE: begin                  // here it is; and where the next tile's starts
                off_r   <= off_q;
                a_state <= A_STOP;
            end
            A_STOP: begin
                off_r   <= off_q;
                first   <= off_c;
                a_state <= A_LIST;
            end
            A_LIST: begin
                stop    <= (off_c < first) ? first : off_c;
                a_state <= A_HSR;
            end
            A_HSR: begin
                hsr_start <= 1'b1;
                a_state   <= A_WAIT;
            end
            A_WAIT: begin
                if (!hsr_start && !hsr_busy) a_state <= A_READY;
            end
            A_READY: begin
                if (hand_over) begin
                    set <= !set;
                    if (tx != last_tx) begin
                        tx      <= tx + 5'd1;
                        tile    <= tile + 9'd1;
                        a_state <= A_COUNT;
                    end else if (ty != last_ty) begin
                        tx      <= 5'd0;
                        tile    <= tile + 9'd20 - 9'(last_tx);   // the lists are 20 tiles a row, whatever is drawn
                        ty      <= ty + 4'd1;
                        a_state <= A_COUNT;
                    end else begin
                        a_state <= A_IDLE;
                    end
                end
            end
            default: a_state <= A_IDLE;
        endcase

        unique case (b_state)
            B_IDLE: ;
            B_TAKE: begin
                if (hand_over) begin
                    sh_start <= 1'b1;
                    written  <= 11'd0;
                    b_tx     <= tx;
                    b_ty     <= ty;
                    b_last   <= a_at_last;
                    b_state  <= B_WAIT;
                end
            end
            B_WAIT: begin
                if (!sh_start && !sh_busy && !pipe_busy && written[10]) b_state <= B_FLUSH;
            end
            B_FLUSH: begin                 // the tile before has been written: this one's turn
                if (!flushing) begin
                    fl_start <= 1'b1;
                    b_state  <= B_NEXT;
                end
            end
            B_NEXT: begin
                fill_half  <= !fill_half;
                tile_timer <= 32'd0;
                if (tile_timer > tile_clocks)    tile_clocks <= tile_timer;
                if (tile_timer > 32'(BUDGET))    over <= over + 32'd1;
                b_state <= b_last ? B_LAST : B_TAKE;
            end
            B_LAST: begin                  // the last tile's colours on their way
                if (!flushing) begin
                    clocks  <= frame_timer;
                    b_state <= B_IDLE;
                    state   <= S_IDLE;
                end
            end
            default: b_state <= B_IDLE;
        endcase

        if (rst) begin
            state   <= S_IDLE;
            a_state <= A_IDLE;
            b_state <= B_IDLE;
            set     <= 1'b0;
            fill_half <= 1'b0;
            clocks  <= 32'd0;
            written <= 11'd0;
        end
    end
`ifndef SYNTHESIS
    // When the frame is done nothing of it is still on its way to the memory.
    always_ff @(posedge clk) begin
        if (!rst) assert (!(state == S_IDLE && (req_valid || flushing)))
            else $error("tile_render: done, with a word still to be written");
        // Pass 2B reads tags only out of a set that Pass 2A is not filling: it
        // takes a tile only when it is done with the one before.
        if (!rst) assert (!(hand_over && (sh_busy || hsr_busy)))
            else $error("tile_render: a tile changes hands while a pass is at work");
    end
`endif
endmodule
