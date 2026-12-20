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
// A record is 64 bytes: 16 fields of 32 bits, low half first in the SDRAM's
// 16-bit words.
//
//   field  bits
//    0     [9:0] xmin   [25:16] xmax     bounding box in pixels, both ends
//    1     [9:0] ymin   [25:16] ymax     included, cut to the screen;
//          [31] translucent              the binner reads fields 0 and 1 only
//    2     E0 of edge 0 (signed)
//    3     [15:0] A, [31:16] B of edge 0 (signed 16 bits each)
//    4, 5  edge 1
//    6, 7  edge 2
//    8     z0
//    9     dzdx
//   10     dzdy
//   11     [15:0] colour, RGB565 (one colour a triangle, until Pass 2B has more)
//   12-15  0
//
// Pass 2A reads fields 0 to 10 (22 memory words). What Pass 2B needs for
// shading and textures will not fit in the four fields left: see
// docs/plan.md, question 7.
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

struct Record {
    std::array<uint32_t, RECORD_FIELDS> f{};

    int xmin() const { return f[0] & 0x3FF; }
    int xmax() const { return (f[0] >> 16) & 0x3FF; }
    int ymin() const { return f[1] & 0x3FF; }
    int ymax() const { return (f[1] >> 16) & 0x3FF; }
    bool translucent() const { return f[1] >> 31; }
    int32_t e0(int edge) const { return int32_t(f[2 + 2 * edge]); }
    int16_t a(int edge) const { return int16_t(f[3 + 2 * edge] & 0xFFFF); }
    int16_t b(int edge) const { return int16_t(f[3 + 2 * edge] >> 16); }
    uint32_t z0() const { return f[8]; }
    uint32_t dzdx() const { return f[9]; }
    uint32_t dzdy() const { return f[10]; }
    uint16_t colour() const { return uint16_t(f[11]); }
};

}  // namespace pvr
