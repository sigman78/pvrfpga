// Formats that the host, the reference model and the hardware share: the
// screen, the tiles, and a triangle's record in the parameter buffer.
//
// Screen. 640x480 pixels, x to the right, y down. A pixel (px, py) stands for
// its centre, (px + 1/2, py + 1/2). Corners are given in sixteenths of a
// pixel and must lie in 0 .. 1023 15/16 in both directions: the host clips
// to that (to the screen, in practice). Depth at a corner is 1 .. 65534,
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
// A triangle has two records, kept in two tables: one for the binner and
// Pass 2A (where it is, how deep), one for Pass 2B (what it looks like). Pass
// 2B reads its record only for triangles of which a pixel shows.
//
// The first is 64 bytes: 16 fields of 32 bits, low half first in the SDRAM's
// 16-bit words.
//
//   field  bits
//    0     [9:0] xmin   [25:16] xmax     bounding box in pixels, both ends
//    1     [9:0] ymin   [25:16] ymax     included, cut to the screen;
//          [31] translucent              the binner reads fields 0 and 1 only
//          [30] no depth test: its pixels win whatever is there (the triangles
//               of a tile are worked in the order they were given)
//          [29] no depth write: a pixel it wins keeps the depth that was there
//               for the tests of later triangles (its own depth is what fog goes by)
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
// The second is 128 bytes, 32 fields. Red, green and blue are planes like
// the depth,
//     c(px, py) = c0 + dcdx * px + dcdy * py   modulo 2^32, in 16.16
// with 0 .. 255 at the corners. The pixel's value is bits 25:16 read as a
// signed number and cut to 0 .. 255. Within what is promised the cut never
// acts (the plane stays between the corners' values); it is there for the
// triangles thinner than a pixel, so that a step gone wild gives a pixel
// too dark or too bright and not one that wraps from one to the other.
//
// S, T and Q are three more planes, whole 32-bit numbers modulo 2^32 (S and T
// signed, Q unsigned): the place in the texture is u = 4096 S / Q and
// v = 4096 T / Q texels, divided for every pixel (pixel.hpp). The host makes
// Q about 2^31 at the corner nearest the eye.
//
//   field
//    0-2   red:   c0, dcdx, dcdy
//    3-5   green
//    6-8   blue
//    9-11  S
//   12-14  T
//   15-17  Q
//   18     [15:0]  where among the texture's smaller copies (pixel.hpp, mip_lod)
//          [16] texture  [17] filtered  [18] from its smaller copies
//          [19] a mix of two of them  [20] fog  [21] dithering
//          [22] the texture has smaller copies
//   19     [23:0] the texture's address  [27:24], [31:28] logarithms of its
//          width and height
//   20-31  0
//
// Pass 2B reads fields 0 to 19 (40 memory words).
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

inline constexpr int MAX_TRIANGLES = 4095;           // numbers 0 .. 4094
inline constexpr uint16_t TAG_NONE = 0xFFF;          // "no triangle here"
inline constexpr uint16_t DEPTH_FAR = 0xFFFF;

inline constexpr int SUB = 16;                       // corner units a pixel
inline constexpr int COORD_MAX = 1024 * SUB - 1;     // largest corner coordinate

inline constexpr int RECORD_FIELDS = 16;
inline constexpr int HSR_FIELDS = 11;                // what Pass 2A reads
inline constexpr int SHADE_RECORD_FIELDS = 32;
inline constexpr int SHADE_FIELDS = 20;              // what Pass 2B reads

struct Record {
    std::array<uint32_t, RECORD_FIELDS> f{};         // the first record
    std::array<uint32_t, SHADE_RECORD_FIELDS> g{};   // the second

    int xmin() const { return f[0] & 0x3FF; }
    int xmax() const { return (f[0] >> 16) & 0x3FF; }
    int ymin() const { return f[1] & 0x3FF; }
    int ymax() const { return (f[1] >> 16) & 0x3FF; }
    bool translucent() const { return f[1] >> 31; }
    bool no_test() const { return (f[1] >> 30) & 1; }
    bool no_write() const { return (f[1] >> 29) & 1; }
    int32_t e0(int edge) const { return int32_t(f[2 + 2 * edge]); }
    int16_t a(int edge) const { return int16_t(f[3 + 2 * edge] & 0xFFFF); }
    int16_t b(int edge) const { return int16_t(f[3 + 2 * edge] >> 16); }
    uint32_t z0() const { return f[8]; }
    uint32_t dzdx() const { return f[9]; }
    uint32_t dzdy() const { return f[10]; }

    // A colour plane's value at a pixel, and the pixel's colour as it goes
    // to the framebuffer. (x, y) and the plane's start belong together: the
    // screen's corner with g[], or a tile's corner with values moved there.
    static int channel(uint32_t v) {
        int c = int32_t(v << 6) >> 22;   // bits 25:16, signed
        return c < 0 ? 0 : c > 255 ? 255 : c;
    }

    static constexpr int PLANES = 6;   // of the second record: red, green, blue, S, T, Q
    uint16_t lod_base() const { return uint16_t(g[18]); }
    bool textured() const { return g[18] >> 16 & 1; }
    bool filtered() const { return g[18] >> 17 & 1; }
    bool mip() const { return g[18] >> 18 & 1; }
    bool two_levels() const { return g[18] >> 19 & 1; }
    bool fog() const { return g[18] >> 20 & 1; }
    bool dither() const { return g[18] >> 21 & 1; }
    bool tex_levels() const { return g[18] >> 22 & 1; }
    uint32_t tex_base() const { return g[19] & 0xFFFFFF; }
    int tex_nu() const { return g[19] >> 24 & 15; }
    int tex_nv() const { return g[19] >> 28 & 15; }
};

}  // namespace pvr
