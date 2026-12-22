// Triangle set-up for Pass 2A: from a triangle's number to its geometry
// record, out of the vertex positions in block RAM (rtl/tile/tile_load.sv).
//
// What comes out is sim/ref_model/indexed.cpp, board_setup, word for word:
// the 22 words that Pass 2A used to fetch (sim/ref_model/format.hpp: the
// bounding box and the depth switches, three edge functions, the depth
// plane), or nothing if the triangle has no area, is culled, or no pixel's
// centre can be in it.
//
//   area   = (x1 - x0)(y2 - y0) - (x2 - x0)(y1 - y0); below 0: vertices 1 and
//            2 change places (or the triangle is left out: culling)
//   edges  A = p.y - q.y, B = q.x - p.x, E0 = 8 A + 8 B + p.x q.y - q.x p.y,
//            less 1 if the edge is neither left nor top: whole numbers
//   depth  across = dz1 dy2 - dz2 dy1, down = dz2 dx1 - dz1 dx2;
//          a step is 2**20 across / area, done as a product with the
//          reciprocal of the area's upper 16 bits (rast_recip, the one the
//          perspective division has) and a shift, rounded; 36 bits are kept;
//          (The depths are the vertices' with the material's bias added, kept
//          within 1 .. 65534.)
//          the start is depth0 + 1/2 + (step_x (8 - x0) + step_y (8 - y0)) / 16
//
// One triangle at a time, 41 clocks from `start` to `done`, of which 16 are
// the reciprocal's. Every product is of two registers into a register and
// fits one 18 x 18 multiplier.
module tile_setup (
    input  logic          clk,
    input  logic          rst,        // synchronous, active high

    input  logic          start,      // one clock, not while busy
    input  logic [11:0]   triangle,
    output logic          busy,
    output logic          done,       // one clock: `record` is there, or the triangle is not drawn
    output logic          drawn,      // with `done`
    output logic [351:0]  record,     // holds until the next `start`

    // The memories.
    output logic [11:0]   tri_raddr,
    input  logic [43:0]   tri_q,
    output logic [11:0]   pos_raddr,
    input  logic [43:0]   pos_q,
    output logic [7:0]    mat_raddr,
    input  logic [21:0]   mat_q
);
    logic [5:0] step;                 // the clock within a triangle; 0: idle

    // ---- the vertices ---------------------------------------------------------------
    logic [11:0] v1, v2;
    logic [13:0] x [3], y [3];
    logic [15:0] z [3];
    logic [1:0]  func;                // the depth function
    logic        no_write;
    logic        cut_out;             // it has an alpha test, if it is translucent
    logic [15:0] z_in, bias;          // a vertex's depth as it is in the memory; what is added to it
    logic [1:0]  cull;

    /* verilator lint_off UNUSEDSIGNAL */
    wire signed [17:0] z_sum = $signed({2'b00, z_in}) + 18'($signed(bias));
    /* verilator lint_on UNUSEDSIGNAL */
    wire [15:0]        z_biased = (z_sum < 18'sd1) ? 16'd1 : (z_sum > 18'sd65534) ? 16'd65534 : z_sum[15:0];

    // ---- differences, the bounding box, the area ------------------------------------
    logic signed [14:0] dx1, dx2, dy1, dy2;
    logic signed [16:0] dz1, dz2;
    logic [13:0]        xlo, xhi, ylo, yhi;
    logic signed [11:0] xmin, xmax, ymin, ymax;
    logic signed [29:0] m1, m2;
    logic signed [30:0] area;
    logic [31:0]        area_abs;

    function automatic logic [13:0] least(input logic [13:0] a, input logic [13:0] b, input logic [13:0] c);
        logic ab, ac, bc;                // side by side: the choice then waits for one comparison, not two
        ab = a < b;
        ac = a < c;
        bc = b < c;
        return (ab && ac) ? a : (!ab && bc) ? b : c;
    endfunction
    function automatic logic [13:0] most(input logic [13:0] a, input logic [13:0] b, input logic [13:0] c);
        logic ab, ac, bc;
        ab = a > b;
        ac = a > c;
        bc = b > c;
        return (ab && ac) ? a : (!ab && bc) ? b : c;
    endfunction

    // A pixel's centre is at 16 p + 8: the first at or after the smallest
    // coordinate, the last at or before the largest, within the screen.
    wire signed [11:0] xmin_c = 12'(({1'b0, xlo} + 15'd7) >> 4);
    wire signed [11:0] ymin_c = 12'(({1'b0, ylo} + 15'd7) >> 4);
    wire signed [11:0] xmax_c = 12'(($signed({1'b0, xhi}) - 15'sd8) >>> 4);
    wire signed [11:0] ymax_c = 12'(($signed({1'b0, yhi}) - 15'sd8) >>> 4);

    // ---- the reciprocal -------------------------------------------------------------
    logic [4:0]  zeros, zeros_r;         // the area's leading zeros, and in a register
    always_comb begin
        zeros = 5'd31;
        for (int i = 0; i < 32; i++)
            if (area_abs[i]) zeros = 5'(31 - i);
    end
    /* verilator lint_off UNUSEDSIGNAL */
    wire [31:0]  normal = area_abs << zeros_r;
    /* verilator lint_on UNUSEDSIGNAL */
    logic [14:0] mantissa;
    logic [4:0]  back;                // the product is shifted right by this (after 4 to the left)
    logic [16:0] recip;

    rast_recip u_recip (.clk, .mantissa, .r(recip));

    // ---- the edges ------------------------------------------------------------------
    logic signed [14:0] ea [3], eb [3];
    logic [27:0]        pq [3], qp [3];
    logic signed [19:0] ab [3];                  // 8 A + 8 B, less the 1
    logic signed [29:0] cc [3];                  // p.x q.y - q.x p.y
    logic signed [31:0] e0 [3];

    // ---- the depth plane ------------------------------------------------------------
    logic signed [31:0] n1, n2, n3, n4;
    logic signed [32:0] across, down;
    logic [33:0]        xl, yl;                  // a cross product times the reciprocal, in two parts
    logic signed [33:0] xh, yh;
    logic signed [53:0] px, py;                  // and whole, times 16
    logic [35:0]        sx, sy;                  // the steps, 36 bits of them
    logic [14:0]        mx, my;                  // 8 - x0, 8 - y0: 15 bits with their sign
    logic [32:0]        sxl, syl;                // a step times that, in two parts
    /* verilator lint_off UNUSEDSIGNAL */
    logic [32:0]        sxh, syh;
    /* verilator lint_on UNUSEDSIGNAL */
    logic [35:0]        tx, ty;                  // and whole, 36 bits
    logic [31:0]        z0;

    // Rounded to the nearest: half of what is shifted out is added first, in a clock of its own.
    logic signed [53:0] half;
    /* verilator lint_off UNUSEDSIGNAL */
    logic signed [53:0] rx, ry;
    wire  signed [53:0] rx_s = rx >>> back;
    wire  signed [53:0] ry_s = ry >>> back;
    /* verilator lint_on UNUSEDSIGNAL */

    assign busy = (step != 6'd0);

    logic [43:0] tri_r, pos_r;
    logic [21:0] mat_r;

    always_ff @(posedge clk) begin
        tri_r <= tri_q;
        pos_r <= pos_q;
        mat_r <= mat_q;
        done <= 1'b0;
        if (step != 6'd0) step <= step + 6'd1;

        unique case (step)
            // The triangle, then its three vertices and its material. A memory's word goes into a register
            // (tri_r, pos_r, mat_r) before anything is done with it.
            6'd4: begin
                pos_raddr <= tri_r[11:0];
                v1        <= tri_r[23:12];
                v2        <= tri_r[35:24];
                mat_raddr <= tri_r[43:36];
            end
            6'd5: pos_raddr <= v1;
            6'd6: pos_raddr <= v2;
            6'd8: begin
                {z_in, y[0], x[0]}           <= pos_r;
                {cut_out, bias, cull, no_write, func} <= mat_r;
            end
            // A vertex's depth gets its bias a clock after its place.
            6'd9: begin
                {z_in, y[1], x[1]} <= pos_r;
                z[0]               <= z_biased;
            end
            6'd10: begin
                {z_in, y[2], x[2]} <= pos_r;
                z[1]               <= z_biased;
            end
            6'd11: begin
                z[2] <= z_biased;
                dx1 <= $signed({1'b0, x[1]}) - $signed({1'b0, x[0]});
                dx2 <= $signed({1'b0, x[2]}) - $signed({1'b0, x[0]});
                dy1 <= $signed({1'b0, y[1]}) - $signed({1'b0, y[0]});
                dy2 <= $signed({1'b0, y[2]}) - $signed({1'b0, y[0]});
                xlo <= least(x[0], x[1], x[2]);
                xhi <= most(x[0], x[1], x[2]);
                ylo <= least(y[0], y[1], y[2]);
                yhi <= most(y[0], y[1], y[2]);
            end
            6'd12: begin
                dz1 <= $signed({1'b0, z[1]}) - $signed({1'b0, z[0]});
                dz2 <= $signed({1'b0, z[2]}) - $signed({1'b0, z[0]});
                m1   <= dx1 * dy2;
                m2   <= dx2 * dy1;
                xmin <= xmin_c;
                ymin <= ymin_c;
                xmax <= (xmax_c > 12'sd639) ? 12'sd639 : xmax_c;
                ymax <= (ymax_c > 12'sd479) ? 12'sd479 : ymax_c;
            end
            6'd13: area <= 31'(m1) - 31'(m2);
            // Drawn or not; a triangle of the other winding has vertices 1 and 2 change places.
            6'd14: begin
                if (area == 31'sd0 || (area[30] && cull == 2'd1) || (!area[30] && cull == 2'd2) || xmin > xmax || ymin > ymax) begin
                    done  <= 1'b1;
                    drawn <= 1'b0;
                    step  <= 6'd0;
                end
                if (area[30]) begin
                    {x[1], y[1], z[1]} <= {x[2], y[2], z[2]};
                    {x[2], y[2], z[2]} <= {x[1], y[1], z[1]};
                    {dx1, dy1, dz1}    <= {dx2, dy2, dz2};
                    {dx2, dy2, dz2}    <= {dx1, dy1, dz1};
                end
                area_abs <= area[30] ? 32'(-area) : 32'(area);
            end
            6'd15: begin
                zeros_r  <= zeros;
                for (int i = 0; i < 3; i++) begin
                    ea[i] <= $signed({1'b0, y[i]}) - $signed({1'b0, y[(i + 1) % 3]});
                    eb[i] <= $signed({1'b0, x[(i + 1) % 3]}) - $signed({1'b0, x[i]});
                    pq[i] <= x[i] * y[(i + 1) % 3];
                    qp[i] <= x[(i + 1) % 3] * y[i];
                end
                n1 <= dz1 * dy2;
                n2 <= dz2 * dy1;
                n3 <= dz2 * dx1;
                n4 <= dz1 * dx2;
            end
            6'd16: begin
                for (int i = 0; i < 3; i++) begin
                    ab[i] <= ((20'(ea[i]) + 20'(eb[i])) <<< 3)
                             - ((ea[i] > 15'sd0 || (ea[i] == 15'sd0 && eb[i] > 15'sd0)) ? 20'sd0 : 20'sd1);
                    cc[i] <= $signed({2'd0, pq[i]}) - $signed({2'd0, qp[i]});
                end
                mantissa <= normal[30:16];
                back     <= 5'd31 - zeros_r;
                half     <= (zeros_r == 5'd31) ? 54'sd0 : (54'sd1 <<< (5'd30 - zeros_r));
                across <= 33'(n1) - 33'(n2);
                down   <= 33'(n3) - 33'(n4);
            end
            6'd17: begin
                for (int i = 0; i < 3; i++) e0[i] <= 32'(ab[i]) + 32'(cc[i]);
                mx <= 15'd8 - 15'(x[0]);
                my <= 15'd8 - 15'(y[0]);
            end
            // The reciprocal is there 16 clocks after its mantissa.
            6'd33: begin
                xl <= across[16:0] * recip;
                xh <= $signed(across[32:17]) * $signed({1'b0, recip});
                yl <= down[16:0] * recip;
                yh <= $signed(down[32:17]) * $signed({1'b0, recip});
            end
            6'd34: begin
                px <= ((54'(xh) <<< 17) + $signed({20'd0, xl})) <<< 4;
                py <= ((54'(yh) <<< 17) + $signed({20'd0, yl})) <<< 4;
            end
            6'd35: begin
                rx <= px + half;
                ry <= py + half;
            end
            6'd36: begin
                sx <= rx_s[35:0];
                sy <= ry_s[35:0];
            end
            // The start: the steps times the way from vertex 0 to pixel (0, 0)'s centre, a sixteenth of it.
            // Modulo 2**36 a number below 0 is its 15 bits less 2**15.
            6'd37: begin
                sxl <= sx[17:0] * mx;
                sxh <= sx[35:18] * mx;
                syl <= sy[17:0] * my;
                syh <= sy[35:18] * my;
            end
            6'd38: begin
                tx <= 36'(sxl) + {sxh[17:0], 18'd0} - (mx[14] ? {sx[20:0], 15'd0} : 36'd0);
                ty <= 36'(syl) + {syh[17:0], 18'd0} - (my[14] ? {sy[20:0], 15'd0} : 36'd0);
            end
            6'd39: z0 <= {z[0], 16'h8000} + 32'((tx + ty) >> 4);
            6'd40: begin
                done  <= 1'b1;
                drawn <= 1'b1;
                step  <= 6'd0;
            end
            default: ;
        endcase

        if (start) begin
            tri_raddr <= triangle;
            step      <= 6'd1;
        end

        if (rst) begin
            step <= 6'd0;
            done <= 1'b0;
        end
    end

    // The record as Pass 2A reads it (sim/ref_model/format.hpp, fields 0 to 10).
    always_comb begin
        record = '0;
        record[0 +: 32]  = {6'd0, xmax[9:0], 6'd0, xmin[9:0]};
        record[32 +: 32] = {1'b0, func[0], no_write, func[1], cut_out, 1'b0, ymax[9:0], 6'd0, ymin[9:0]};
        for (int i = 0; i < 3; i++) begin
            record[64 * (i + 1) +: 32]      = e0[i];
            record[64 * (i + 1) + 32 +: 32] = {16'(eb[i]), 16'(ea[i])};
        end
        record[32 * 8 +: 32]  = z0;
        record[32 * 9 +: 32]  = sx[31:0];
        record[32 * 10 +: 32] = sy[31:0];
    end
endmodule
