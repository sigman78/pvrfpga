// The frame out of the memory into block RAM, once, before the first tile:
// vertex positions and attributes, triangles, materials, and the tile lists
// the PC made.
//
// The frame's words are sim/ref_model/indexed.hpp's, from frame_base:
//
//   4            how many vertices ([12:0]; [15] they are of 12 words, not 9), triangles, materials, list entries
//   3 a vertex   positions: [13:0] x, [27:14] y, [43:28] depth, [47:44] e
//   6 a vertex   attributes: [23:0] q, [47:24] s, [71:48] t, [79:72] red,
//                [87:80] green, [95:88] blue
//   or 9         and [115:96], [135:116] a second pair of coordinates, [143:136] alpha; without them 0 and 255
//   3 a triangle [11:0] a vertex, [15:12] four bits of the material
//   8 a material modes, the MIP word's bias, the texture (2), what is beyond
//                its sides and how its texels are read, the depth bias, how a translucent triangle goes
//                over what is there, the reference of its alpha test; of the first word
//                [6] no depth test, [7] no depth write, [11:10] culling are
//                kept a second time, for Pass 2A, with whether there is an alpha test
//   301          where each tile's list starts among the entries
//   1 an entry   [11:0] the triangle, [15] it is translucent
//
// Each part is one run of reads; nothing is read twice and the memory's rows
// are taken in order. Afterwards the tile pass reads the memories here: a
// word comes two clocks after its address (one for the memory, one for a
// register that has nothing to do but stand next to it: a block RAM's word is
// late in its clock, and the large ones are spread over the chip), the
// offsets one clock after.
//
// A frame that claims more than the memories hold (4,096 vertices and
// triangles, 256 materials, LIST_LEN entries) is read up to that and no
// further; the parts behind are still looked for where the claimed sizes put
// them.
module tile_load #(
    parameter int unsigned AW       = 24,
    parameter int unsigned LIST_AW  = 14           // the lists have 2**LIST_AW entries in all
) (
    input  logic                 clk,
    input  logic                 rst,        // synchronous, active high

    input  logic                 start,      // one clock, not while busy
    output logic                 busy,
    input  logic [AW-1:0]        frame_base,
    output logic [12:0]          triangles,  // how many the frame has, 0 .. 4096

    // The memories. Positions and triangles are read by one pass at a time.
    input  logic [11:0]          pos_raddr,
    output logic [43:0]          pos_q,      // [13:0] x, [27:14] y, [43:28] depth
    input  logic [11:0]          att_raddr,
    output logic [143:0]         att_q,      // the attributes' words, the first lowest
    // Pass 2B's own copies, so that it reads while Pass 2A does: a vertex's
    // place and exponent beside its attributes, and the triangles.
    output logic [31:0]          att_pos_q,  // [13:0] x, [27:14] y, [31:28] e
    input  logic [11:0]          tri2_raddr,
    output logic [43:0]          tri2_q,
    input  logic [11:0]          tri_raddr,
    output logic [43:0]          tri_q,      // [11:0], [23:12], [35:24] its vertices, [43:36] its material
    input  logic [7:0]           mat_raddr,
    output logic [21:0]          mat_q,      // [1:0] the depth function (rtl/tile/tile_hsr.sv), [2] no depth write,
                                             // [4:3] culling, [20:5] the depth bias, signed, [21] an alpha test
    input  logic [7:0]           look_raddr,
    output logic [105:0]         look_q,     // a material's first four words, the first lowest, 6 bits of the fifth, and of
                                             // the seventh [88] and [71:70] the blend function, [79:72] the alpha,
                                             // [87:80] the alpha test's reference; [96:89] the second material; as one: [97] the
                                             // vertices' second pair of coordinates, [99:98] the logarithm of a factor;
                                             // [102:100] the colour combine mode, [103] the texel's alpha is left out, [104] the
                                             // vertices', [105] the vertices' colour comes last
    input  logic [8:0]           off_raddr,  // 0 .. 300
    output logic [15:0]          off_q,
    input  logic [LIST_AW-1:0]   list_raddr,
    output logic [12:0]          list_q,     // [11:0] the triangle, [12] translucent

    output logic                 req_valid,  // reads only
    input  logic                 req_ready,
    output logic [AW-1:0]        req_addr,
    input  logic                 rsp_valid,
    input  logic [15:0]          rsp_rdata
);
    typedef enum logic [2:0] {P_HEAD, P_POS, P_ATT, P_TRI, P_MAT, P_OFF, P_ENT, P_DONE} part_t;
    typedef enum logic [1:0] {L_IDLE, L_PLAN, L_GO, L_RUN} state_t;
    part_t  part;
    state_t state;

    logic          longer;                   // the vertices are of 12 words
    logic [14:0]   n_vertices;
    logic [15:0]   n_triangles, n_materials, n_entries;
    logic [AW-1:0] part_base;                // where the part to come starts
    logic [16:0]   len, asked, got;          // of the run: words in all, asked for, there
    logic [15:0]   item;                     // which vertex, triangle, ... the word belongs to
    logic [15:0]   w6, w7;
    logic [3:0]    sub;                      // which of its words
    logic [15:0]   w0, w1, w2, w3, w4, w5;     // its words so far

    function automatic logic [16:0] at_most(input logic [16:0] n, input logic [16:0] most);
        return (n > most) ? most : n;
    endfunction

    // How long the part's run is, and how far its words reach in the memory:
    // sums of shifted counts, into registers before anything is decided by them.
    wire [16:0] vertices_c  = at_most(17'(n_vertices), 17'd4096);
    wire [16:0] triangles_c = at_most(17'(n_triangles), 17'd4096);
    wire [16:0] materials_c = at_most(17'(n_materials), 17'd256);
    logic [16:0] part_len, part_len_c;
    logic [19:0] part_words, part_words_c;
    always_comb begin
        unique case (part)
            P_HEAD:  begin part_len_c = 17'd4;                              part_words_c = 20'd4; end
            P_POS:   begin part_len_c = vertices_c + (vertices_c << 1);     part_words_c = 20'(n_vertices) + (20'(n_vertices) << 1); end
            P_ATT:   begin       // 6 or 9 a vertex
                part_len_c   = longer ? vertices_c + (vertices_c << 3) : (vertices_c << 1) + (vertices_c << 2);
                part_words_c = longer ? 20'(n_vertices) + (20'(n_vertices) << 3) : (20'(n_vertices) << 1) + (20'(n_vertices) << 2);
            end
            P_TRI:   begin part_len_c = triangles_c + (triangles_c << 1);   part_words_c = 20'(n_triangles) + (20'(n_triangles) << 1); end
            P_MAT:   begin part_len_c = materials_c << 3;                   part_words_c = 20'(n_materials) << 3; end
            P_OFF:   begin part_len_c = 17'd301;                            part_words_c = 20'd301; end
            default: begin part_len_c = at_most(17'(n_entries), 17'd1 << LIST_AW); part_words_c = 20'd0; end
        endcase
    end

    assign busy      = (state != L_IDLE);
    always_ff @(posedge clk) triangles <= 13'(at_most(17'(n_triangles), 17'd4096));   // (there long before the first tile)

    // The last word of a vertex, a triangle, ...
    wire [3:0] sub_last = (part == P_POS || part == P_TRI) ? 4'd2 : (part == P_HEAD) ? 4'd3 :
                          (part == P_ATT) ? (longer ? 4'd8 : 4'd5) : (part == P_MAT) ? 4'd7 : 4'd0;

    // ---- the memories ---------------------------------------------------------------
    logic        pos_we, att_we, att2_we, tri_we, mat_we, look_we, off_we, list_we;

    assign pos_we  = (state == L_RUN) && rsp_valid && part == P_POS && sub == 4'd2;
    assign att_we  = (state == L_RUN) && rsp_valid && part == P_ATT && sub == 4'd5;
    assign att2_we = (state == L_RUN) && rsp_valid && part == P_ATT && sub == sub_last;
    assign tri_we  = (state == L_RUN) && rsp_valid && part == P_TRI && sub == 4'd2;
    assign mat_we  = (state == L_RUN) && rsp_valid && part == P_MAT && sub == 4'd7;
    assign look_we = (state == L_RUN) && rsp_valid && part == P_MAT && sub == 4'd7;
    assign off_we  = (state == L_RUN) && rsp_valid && part == P_OFF;
    assign list_we = (state == L_RUN) && rsp_valid && part == P_ENT;

    logic [43:0] pos_m;
    logic [95:0] att_m;
    logic [47:0] att2_m;
    logic [43:0] tri_m, tri2_m;
    logic [31:0] att_pos_m;
    logic [21:0] mat_m;
    logic [105:0] look_m;
    logic [12:0] list_m;

    ram_sync #(.WIDTH(44), .DEPTH(4096)) u_pos (
        .clk, .wr_en(pos_we), .wr_addr(item[11:0]), .wr_data({rsp_rdata[11:0], w1, w0}),
        .rd_en(1'b1), .rd_addr(pos_raddr), .rd_data(pos_m)
    );
    ram_sync #(.WIDTH(96), .DEPTH(4096)) u_att (
        .clk, .wr_en(att_we), .wr_addr(item[11:0]), .wr_data({rsp_rdata, w4, w3, w2, w1, w0}),
        .rd_en(1'b1), .rd_addr(att_raddr), .rd_data(att_m)
    );
    // The second pair and the alpha by themselves: written when the vertex's last word is there, or as 0 and 255 if there are none.
    ram_sync #(.WIDTH(48), .DEPTH(4096)) u_att2 (
        .clk, .wr_en(att2_we), .wr_addr(item[11:0]), .wr_data(longer ? {rsp_rdata, w7, w6} : {8'd255, 40'd0}),
        .rd_en(1'b1), .rd_addr(att_raddr), .rd_data(att2_m)
    );
    ram_sync #(.WIDTH(44), .DEPTH(4096)) u_tri (
        .clk, .wr_en(tri_we), .wr_addr(item[11:0]),
        .wr_data({w1[15:12], w0[15:12], rsp_rdata[11:0], w1[11:0], w0[11:0]}),
        .rd_en(1'b1), .rd_addr(tri_raddr), .rd_data(tri_m)
    );
    ram_sync #(.WIDTH(32), .DEPTH(4096)) u_pos2 (
        .clk, .wr_en(pos_we), .wr_addr(item[11:0]), .wr_data({rsp_rdata[15:12], w1[11:0], w0}),
        .rd_en(1'b1), .rd_addr(att_raddr), .rd_data(att_pos_m)
    );
    ram_sync #(.WIDTH(44), .DEPTH(4096)) u_tri2 (
        .clk, .wr_en(tri_we), .wr_addr(item[11:0]),
        .wr_data({w1[15:12], w0[15:12], rsp_rdata[11:0], w1[11:0], w0[11:0]}),
        .rd_en(1'b1), .rd_addr(tri2_raddr), .rd_data(tri2_m)
    );
    ram_sync #(.WIDTH(22), .DEPTH(256)) u_mat (
        .clk, .wr_en(mat_we), .wr_addr(item[7:0]), .wr_data({|rsp_rdata[7:0], w5, w0[11:10], w0[7], w0[12], w0[6]}),
        .rd_en(1'b1), .rd_addr(mat_raddr), .rd_data(mat_m)
    );
    ram_sync #(.WIDTH(106), .DEPTH(256)) u_look (
        .clk, .wr_en(look_we), .wr_addr(item[7:0]), .wr_data({w4[9], w6[7:3], w4[8:6], rsp_rdata[15:8], w6[2], rsp_rdata[7:0], w6[15:8], w6[1:0], w4[5:0], w3, w2, w1, w0}),
        .rd_en(1'b1), .rd_addr(look_raddr), .rd_data(look_m)
    );
    ram_sync #(.WIDTH(16), .DEPTH(512)) u_off (
        .clk, .wr_en(off_we), .wr_addr(item[8:0]), .wr_data(rsp_rdata),
        .rd_en(1'b1), .rd_addr(off_raddr), .rd_data(off_q)
    );
    ram_sync #(.WIDTH(13), .DEPTH(1 << LIST_AW)) u_list (
        .clk, .wr_en(list_we), .wr_addr(item[LIST_AW-1:0]), .wr_data({rsp_rdata[15], rsp_rdata[11:0]}),
        .rd_en(1'b1), .rd_addr(list_raddr), .rd_data(list_m)
    );

    always_ff @(posedge clk) begin
        pos_q  <= pos_m;
        att_q  <= {att2_m, att_m};
        att_pos_q <= att_pos_m;
        tri2_q <= tri2_m;
        look_q <= look_m;
        tri_q  <= tri_m;
        mat_q  <= mat_m;
        list_q <= list_m;
    end

    // ---- the runs -------------------------------------------------------------------

    always_ff @(posedge clk) begin
        unique case (state)
            L_IDLE: ;
            L_PLAN: begin
                part_len   <= part_len_c;
                part_words <= part_words_c;
                state      <= L_GO;
            end
            // The part's run is set off, or the part passed over if it is empty.
            L_GO: begin
                asked     <= 17'd0;
                got       <= 17'd0;
                item      <= 16'd0;
                sub       <= 4'd0;
                len       <= part_len;
                req_addr  <= part_base;
                part_base <= part_base + AW'(part_words);
                if (part == P_DONE) begin
                    state <= L_IDLE;
                end else if (part_len == 17'd0) begin
                    part  <= part_t'(part + 3'd1);
                    state <= L_PLAN;
                end else begin
                    req_valid <= 1'b1;
                    state     <= L_RUN;
                end
            end
            L_RUN: begin
                if (req_valid && req_ready) begin
                    asked    <= asked + 17'd1;
                    req_addr <= req_addr + AW'(1);
                    if (asked + 17'd1 == len) req_valid <= 1'b0;
                end
                if (rsp_valid) begin
                    got <= got + 17'd1;
                    if (sub == 4'd0) w0 <= rsp_rdata;
                    if (sub == 4'd1) w1 <= rsp_rdata;
                    if (sub == 4'd2) w2 <= rsp_rdata;
                    if (sub == 4'd3) w3 <= rsp_rdata;
                    if (sub == 4'd4) w4 <= rsp_rdata;
                    if (sub == 4'd5) w5 <= rsp_rdata;
                    if (sub == 4'd6) w6 <= rsp_rdata;
                    if (sub == 4'd7) w7 <= rsp_rdata;
                    if (sub == sub_last) begin
                        sub  <= 4'd0;
                        item <= item + 16'd1;
                    end else begin
                        sub <= sub + 4'd1;
                    end
                    if (part == P_HEAD) begin
                        unique case (sub)
                            4'd0:    {longer, n_vertices} <= rsp_rdata;
                            4'd1:    n_triangles <= rsp_rdata;
                            4'd2:    n_materials <= rsp_rdata;
                            default: n_entries   <= rsp_rdata;
                        endcase
                    end
                    if (got + 17'd1 == len) begin
                        part  <= part_t'(part + 3'd1);
                        state <= L_PLAN;
                    end
                end
            end
            default: state <= L_IDLE;
        endcase

        if (start) begin
            part      <= P_HEAD;
            part_base <= frame_base;
            state     <= L_PLAN;
        end

        if (rst) begin
            state       <= L_IDLE;
            req_valid   <= 1'b0;
            n_triangles <= 16'd0;
        end
    end
endmodule
