// Formats that the host, the reference model and the hardware share: the
// screen, the tiles, and a triangle's record in the parameter buffer.
//
// Screen. 640x480 pixels, x to the right, y down. A pixel (px, py) stands for
// its centre, (px + 1/2, py + 1/2). Vertices are given in sixteenths of a
// pixel and must lie in 0 .. 1023 15/16 in both directions: the host clips
// to that (to the screen, in practice). Depth at a vertex is 1 .. 65534,
// smaller is nearer, and changes linearly across the screen.
//
// Which pixels. Those whose centre is inside the triangle. A centre exactly
// on an edge belongs to the triangle if the edge is a left edge or a
// horizontal top edge, and not otherwise; so two triangles that share an edge
// never both draw a pixel and never leave one out.
//
// The record puts this into three edge functions. For an edge,
//     E(px, py) = E0 + 16 * A * px + 16 * B * py
// is twice the area (in 1/256 pixel^2) of the triangle that the edge makes
// with the pixel's centre, minus 1 if the edge is neither left nor top. The
// pixel is covered when all three are >= 0, that is, when none of the three
// sign bits is set. Nothing here is rounded.
//
// Depth is a plane, in 16.16 fixed point, taken modulo 2^32:
//     z(px, py) = z0 + dzdx * px + dzdy * py,   depth = bits 31:16
// z0 is the plane's value at pixel (0, 0), which may be far outside the
// triangle and outside 0 .. 65535: only its low 32 bits are kept, and that is
// enough, because at a covered pixel the true value is back in range. The
// steps are rounded to the nearest; over the screen that adds up to less
// than 1/128 of a depth unit. For a triangle thinner than a pixel the steps
// are a difference divided by next to nothing, and nothing is promised.
//
// A triangle has two records, kept in two tables: the geometry record for the binner and
// Pass 2A (where it is, how deep), the shading record for Pass 2B (what it looks like). Pass
// 2B reads its record only for triangles with a visible pixel.
//
// The geometry record is 64 bytes: 16 fields of 32 bits, low half first in the SDRAM's
// 16-bit words.
//
//   field  bits
//    0     [9:0] xmin   [25:16] xmax     bounding box in pixels, both ends
//    1     [9:0] ymin   [25:16] ymax     included, clipped to the screen;
//          [31] translucent              the binner reads fields 0 and 1 only
//          [28] and [30]: how a pixel's depth is tested against the one that is
//               there. Neither: nearer wins. [30]: it wins whatever is there (the
//               triangles of a tile are worked in the order they were given).
//               [28]: nearer or equal wins. Both: only equal wins
//          [29] no depth write: a pixel it wins keeps the depth that was there
//               for the tests of later triangles (its own depth is what fog goes by)
//          [27] of a triangle in a translucent list: it has an alpha test (field 20)
//    2     E0 of edge 0 (signed)
//    3     [15:0] A, [31:16] B of edge 0 (signed 16 bits each)
//    4, 5  edge 1
//    6, 7  edge 2
//    8     z0
//    9     dzdx
//   10     dzdy
//   11-15  0
//
// Pass 2A reads fields 0 to 10 (22 memory words).
//
// The shading record is 132 bytes, 33 fields. Red, green and blue are planes like
// the depth,
//     c(px, py) = c0 + dcdx * px + dcdy * py   modulo 2^32, in 16.16
// with 0 .. 255 at the vertices. The pixel's value is bits 25:16 read as a
// signed number and clamped to 0 .. 255 (linear on the screen; or in perspective, below). Within what is promised the clamp never
// acts (the plane stays between the vertices' values); it is there for the
// triangles thinner than a pixel, so that a step gone wild gives a pixel
// too dark or too bright and not one that wraps from one to the other.
//
// S, T and Q are three more planes, whole 32-bit numbers modulo 2^32 (S and T
// signed, Q unsigned): the texture coordinates are u = 4096 S / Q and
// v = 4096 T / Q texels, divided for every pixel (pixel.hpp). The host makes
// Q about 2^31 at the vertex nearest the eye.
//
//   field
//    0-2   red:   c0, dcdx, dcdy
//    3-5   green
//    6-8   blue
//    9-11  S
//   12-14  T
//   15-17  Q
//   18     [15:0]  mipmapping enabled: where among the texture's MIP levels (pixel.hpp, mip_lod); disabled: the
//                  fixed level, times 16
//          [16] texture  [17] filtered  [18] mipmapping enabled
//          [19] trilinear: a blend of two of them  [20] fog  [21] dithering
//          [22] the texture has MIP levels
//          [24:23], [26:25] beyond the texture's sides, across and down
//               (0 it repeats, 1 its edge goes on, 2 it is mirrored)
//          [28:27] what a texel's word is: 0 RGB565, 1 ARGB1555, 2 ARGB4444
//   19     [23:0] the texture's address  [27:24], [31:28] logarithms of its
//          width and height
//   20     for a triangle in a translucent list: [1:0] how it goes over what is there
//          (0 in its place, 1 added, 2 blended by the alpha, 3 modulate; with [5], as 4 more: 4 modulate
//          2x, 5 added signed), [3:2] the depth function
//          (DEPTH_LESS ..) and [4] no depth write once more, for the test at the end, [15:8] the alpha,
//          which the texel's is multiplied by, [23:16] the reference of the alpha test: a pixel
//          whose alpha is below it is not there, neither its colour nor its depth (0: no test); [6] the texel's alpha is
//          left out of the pixel's, [7] the vertices' is
//   21-23  S of the second texture, if there is one (its Q is the first's)
//   24-26  T of it
//   27     as 18, [28:0], for the second texture ([20] and [21] are 0)
//   28     as 19 for it
//   29     [2:0] how its colour goes over the first's (the functions of field 20, all three bits here), [10:3] its
//          material's alpha, [11] there is a second texture;
//          [14:12] the first texture's colour combine mode (COMBINE_MODULATE ..), [15] the vertex colour comes last;
//          [16], [17] the second's texels' alpha, the vertices' alpha are left out of its weight;
//          [18] red, green and blue are in perspective, [19] the vertices' alpha is
//   30-32  the vertices' alpha, a plane like a colour's
//
// Pass 2B reads all of them.
//
// Colour in perspective. What changes evenly on the screen is not a colour c but C = c * Q / 256, rounded to the nearest at
// the vertices; a pixel's colour is C / Q, divided as a texture coordinate is, to the nearest, clamped to 0 .. 255 (pixel.hpp,
// perspective_channel). C is a whole number, so its plane has no half unit. The alpha is by itself: where it is 255 at all three vertices
// it stays a plane of 255 as without perspective.
//
// The pixel's colour. The first texture's colour and the vertex colour are combined by the colour combine mode; the
// second texture goes over that, as a translucent pixel goes over the tile's. Or, with the vertex colour last, the second texture goes over
// the first and what they give is combined with the vertex colour. Without a first texture its place is the vertex colour's, in either order.
// Then comes the fog.
//
// Alpha. The material's times the vertices', and that times the texel's, 255 standing for 1. The first texture's and material's is
// the pixel's alpha, the second's the weight of the second texture. Either material can leave the texel's or the vertices' out.
#pragma once
#include <array>
#include <cstdint>

namespace pvr {

inline constexpr int SCREEN_W = 640;
inline constexpr int SCREEN_H = 480;
inline constexpr int TILE = 32;                      // pixels a side
inline constexpr int TILES_X = SCREEN_W / TILE;      // 20
inline constexpr int TILES_Y = SCREEN_H / TILE;      // 15
inline constexpr int TILES = TILES_X * TILES_Y;      // 300

// Which tiles are drawn, and in which order: those from `first` to `last`, by rows or by columns. (Tiles are counted by rows either way.)
struct TileRun {
    int first = 0, last = TILES - 1;
    bool columns = false;
    // The tile that is drawn as number `at` of the whole screen, and the other way round.
    static int tile_at(int at, bool columns) { return columns ? at % TILES_Y * TILES_X + at / TILES_Y : at; }
    static int place_of(int tile, bool columns) { return columns ? tile % TILES_X * TILES_Y + tile / TILES_X : tile; }
    int begin() const { return place_of(first, columns); }
    int end() const { return place_of(last, columns) + 1; }
    bool has(int tile) const { return place_of(tile, columns) >= begin() && place_of(tile, columns) < end(); }
};

inline constexpr int MAX_TRIANGLES = 4095;           // numbers 0 .. 4094
inline constexpr uint16_t TAG_NONE = 0xFFF;          // "no triangle here"
inline constexpr uint16_t DEPTH_FAR = 0xFFFF;

// The depth functions, as a material's mode word and field 1 have them: bit 0 is "no depth test".
inline constexpr int DEPTH_LESS = 0, DEPTH_ALWAYS = 1, DEPTH_LEQUAL = 2, DEPTH_EQUAL = 3;
// What is seen beyond a texture's sides.
inline constexpr int WRAP_REPEAT = 0, WRAP_CLAMP = 1, WRAP_MIRROR = 2;
// What a texel's 16 bits are.
inline constexpr int TEX_565 = 0, TEX_1555 = 1, TEX_4444 = 2;

// How a translucent triangle's pixel goes over the colour that is there (pixel.hpp, over()).
inline constexpr int BLEND_REPLACE = 0, BLEND_ADD = 1, BLEND_ALPHA = 2, BLEND_MODULATE = 3, BLEND_MODULATE2 = 4, BLEND_SIGNED = 5;
// How a texture's colour and the vertex colour are combined (pixel.hpp, combine()).
inline constexpr int COMBINE_MODULATE = 0, COMBINE_MODULATE2 = 1, COMBINE_ADD = 2, COMBINE_SIGNED = 3, COMBINE_DECAL = 4, COMBINE_TEXTURE = 5;

inline constexpr int SUB = 16;                       // vertex units a pixel
inline constexpr int COORD_MAX = 1024 * SUB - 1;     // largest vertex coordinate

inline constexpr int GEOM_RECORD_FIELDS = 16;
inline constexpr int HSR_FIELDS = 11;                // what Pass 2A reads
inline constexpr int SHADE_RECORD_FIELDS = 33;
inline constexpr int SHADE_FIELDS = 33;              // what Pass 2B reads

struct Record {
    std::array<uint32_t, GEOM_RECORD_FIELDS> geom{};    // the geometry record
    std::array<uint32_t, SHADE_RECORD_FIELDS> shade{};  // the shading record

    int xmin() const { return geom[0] & 0x3FF; }
    int xmax() const { return (geom[0] >> 16) & 0x3FF; }
    int ymin() const { return geom[1] & 0x3FF; }
    int ymax() const { return (geom[1] >> 16) & 0x3FF; }
    bool translucent() const { return geom[1] >> 31; }
    static uint32_t depth_bits(int func) { return uint32_t(func & 1) << 30 | uint32_t(func >> 1 & 1) << 28; }
    int depth_func() const { return int((geom[1] >> 30 & 1) | (geom[1] >> 28 & 1) << 1); }
    bool always() const { return depth_func() == DEPTH_ALWAYS; }
    // Does a pixel at depth d win over what is there?
    bool wins(uint16_t d, uint16_t there) const {
        switch (depth_func()) {
            case DEPTH_LESS: return d < there;
            case DEPTH_LEQUAL: return d <= there;
            case DEPTH_EQUAL: return d == there;
            default: return true;
        }
    }
    bool no_write() const { return (geom[1] >> 29) & 1; }
    // The look before shading: a pixel at depth d cannot be drawn any more once `landed` has been written there, as
    // long as depths only come nearer. (LESS would lose at the same depth too; one comparison does for all.)
    bool hidden_behind(uint16_t d, uint16_t landed) const { return !always() && d > landed; }
    bool sends_farther() const { return always() && !no_write(); }   // but this one's need not come nearer
    // Its pixels may turn out not to be there. Only for a triangle taken from a translucent list, which is not
    // always what translucent() says: a record the board has set up does not know its list.
    bool cut_out() const { return geom[1] >> 27 & 1; }
    int32_t e0(int edge) const { return int32_t(geom[2 + 2 * edge]); }
    int16_t a(int edge) const { return int16_t(geom[3 + 2 * edge] & 0xFFFF); }
    int16_t b(int edge) const { return int16_t(geom[3 + 2 * edge] >> 16); }
    uint32_t z0() const { return geom[8]; }
    uint32_t dzdx() const { return geom[9]; }
    uint32_t dzdy() const { return geom[10]; }

    // A colour plane's value at a pixel, and the pixel's colour as it goes
    // to the framebuffer. (x, y) and the plane's start belong together: the
    // screen's origin with shade[], or a tile's origin with values moved there.
    static int channel(uint32_t v) {
        int c = int32_t(v << 6) >> 22;   // bits 25:16, signed
        return c < 0 ? 0 : c > 255 ? 255 : c;
    }

    static constexpr int PLANES = 9;   // of the shading record: red, green, blue, S, T, Q, the second texture's S and T, alpha
    static constexpr int plane_at(int i) { return i < 6 ? 3 * i : i < 8 ? 21 + 3 * (i - 6) : 30; }   // the field of plane i's start
    bool has_second() const { return shade[29] >> 11 & 1; }
    int second_blend() const { return int(shade[29] & 7); }
    int second_alpha() const { return int(shade[29] >> 3 & 255); }
    int combine() const { return int(shade[29] >> 12 & 7); }
    bool color_last() const { return shade[29] >> 15 & 1; }
    // A material's alpha (0 the first's, 1 the second's) with the vertices' and the texel's, as far as they count.
    int alpha_of(int which, int vertices, int texels) const {
        uint32_t out = which ? shade[29] >> 16 : shade[20] >> 6;
        int own = which ? second_alpha() : alpha();
        if (!(out & 2)) own = (own * (vertices + 1)) >> 8;
        return (((out & 1) ? 255 : texels) * (own + 1)) >> 8;
    }
    bool persp_color() const { return shade[29] >> 18 & 1; }
    bool persp_alpha() const { return shade[29] >> 19 & 1; }
    static uint32_t persp_bits(bool color, bool alpha) { return uint32_t(color) << 18 | uint32_t(alpha) << 19; }
    static uint32_t combine_bits(int mode, bool last) { return uint32_t(mode) << 12 | uint32_t(last) << 15; }
    static uint32_t alpha_bits(bool no_tex, bool no_vtx) { return uint32_t(no_tex) | uint32_t(no_vtx) << 1; }
    // The second texture as the first of a record.
    Record second() const {
        Record r;
        r.shade[18] = shade[27], r.shade[19] = shade[28];
        return r;
    }
    uint16_t lod_base() const { return uint16_t(shade[18]); }
    bool textured() const { return shade[18] >> 16 & 1; }
    bool filtered() const { return shade[18] >> 17 & 1; }
    bool mip() const { return shade[18] >> 18 & 1; }
    bool trilinear() const { return shade[18] >> 19 & 1; }
    bool fog() const { return shade[18] >> 20 & 1; }
    bool dither() const { return shade[18] >> 21 & 1; }
    bool tex_levels() const { return shade[18] >> 22 & 1; }
    int wrap_u() const { return shade[18] >> 23 & 3; }
    int wrap_v() const { return shade[18] >> 25 & 3; }
    int tex_format() const { return shade[18] >> 27 & 3; }
    uint32_t tex_base() const { return shade[19] & 0xFFFFFF; }
    int tex_nu() const { return shade[19] >> 24 & 15; }
    int tex_nv() const { return shade[19] >> 28 & 15; }
    static uint32_t end_bits(int func, bool no_write) { return uint32_t(func) << 2 | uint32_t(no_write) << 4; }
    static uint32_t blend_bits(int blend) { return uint32_t(blend & 3) | uint32_t(blend >> 2 & 1) << 5; }
    int blend() const { return int((shade[20] & 3) | (shade[20] >> 5 & 1) << 2); }
    int alpha() const { return int(shade[20] >> 8 & 255); }
    int alpha_ref() const { return int(shade[20] >> 16 & 255); }
};

}  // namespace pvr
