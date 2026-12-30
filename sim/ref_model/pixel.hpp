// What happens to one pixel in Pass 2B, after its triangle's values are
// known: perspective division, choice of MIP level, the texels and their
// bilinear blend, fog, and the way to a 16-bit colour.
//
// This arithmetic is the sibling project's, word for word
// (https://github.com/sigman78/fpga3d, sim/models/raster_model.py, where each
// piece is explained at length): its hardware for it is proven and has run on
// the board, and rtl/shade/ has it as it was. `pvr_ref test` holds every function here to what
// that model gives (golden/pixel_vectors.txt, scripts/pixel_vectors.py).
//
// In short:
//   u = 4096 * S / Q texels, in sixteenths, signed (within +-4096 texels): Q's leading zeros n are shifted out, the reciprocal of its
//       upper 16 bits comes from a table, S << n is truncated to 18 bits.
//   level = (base + 32 n - the 5 bits below Q's first 1) / 16, in sixteenths
//       of a level; trilinear: the pixel blends its own and the next.
//   A texture is 1 << nu by 1 << nv texels (0 .. 8 each) in Morton order,
//       its MIP levels behind it; a texel is a 16-bit colour, or 15 or 12
//       bits of colour and the rest alpha (not in the sibling project).
//   Beyond its sides a texture repeats, or its edge texels go on, or it is
//       mirrored: that is settled for each texel looked up, in its level.
//       (The sibling project's repeats; it keeps 12 bits of u.)
//   Filtered (bilinear): the four texels around, blended by 4 bits of fraction each way.
//   colour = texel * (vertex colour + 1) >> 8, or another combine mode; then fog by a table of 64
//       amounts over the depth; then, with dithering, onto the framebuffer's
//       scale plus a number from a 4x4 pattern.
//   alpha = texel's * (own + 1) >> 8 with own = material's * (vertices' + 1) >> 8, for translucent triangles; it is
//       what they are blended by, and what an alpha test looks at.
#pragma once
#include <array>
#include <cstdint>

#include "format.hpp"

namespace pvr {

struct Rgb {
    int r, g, b;
};
struct Rgba : Rgb {
    int a;                                          // 0 nothing of it .. 255 all of it
};

Rgb expand565(uint16_t word);
Rgba expand(int format, uint16_t word);             // a texel (format.hpp, TEX_565 ..); without an alpha: 255
uint16_t to565(Rgb c, int x, int y, bool dither);

// A translucent pixel `s` over the colour `d` of the tile, a channel at a time, 8 bits each. With
// w = alpha + (alpha >> 7), 0 .. 256:
//   replace    s
//   add        d + (s w >> 8), at most 255
//   alpha      d + ((s - d) w >> 8), rounded down
//   modulate   d (s + 1) >> 8
//   modulate 2x      d (s + 1) >> 7, at most 255
//   add signed       d + s - 128, within 0 .. 255
Rgb over(int blend, int alpha, Rgb s, Rgb d);

// A texture's colour `t` and the vertex colour `c`, a channel at a time, 8 bits each; the sibling project's colour
// combine modes (its `lit`; golden/combine_vectors.txt), and the texture alone:
//   modulate      t (c + 1) >> 8
//   modulate 2x   t (c + 1) >> 7, at most 255
//   add           t + c, at most 255
//   add signed    t + c - 128, within 0 .. 255
//   decal         c + ((t - c) w >> 8), rounded down, with w = a + (a >> 7) of the texture's alpha
//   texture       t
Rgb combine(int mode, Rgba t, Rgb c);

using FogTable = std::array<uint8_t, 64>;
int fog_weight(const FogTable& table, int depth);   // 0 .. 256

int leading_zeros(uint32_t q);                      // 0 .. 31
int reciprocal(int mantissa);                       // 32768 .. 65536
struct TexCoord {
    int u, v;                                       // sixteenths of a texel of level 0, signed, 18 bits
};
TexCoord perspective(uint32_t s, uint32_t t, uint32_t q);
// A colour channel or an alpha in perspective: 256 C / Q as `perspective` has it with C for S, in 256ths, to the nearest whole number, 0 .. 255.
int perspective_channel(uint32_t c, uint32_t q);

int mip_lod(uint32_t q, uint16_t base);
int mip_level(uint32_t q, uint16_t base, int last);
struct Levels {
    int own, next, frac;
};
Levels mip_levels(uint32_t q, uint16_t base, int last);

struct Texture {
    uint32_t base = 0;      // word address, a multiple of 64
    int nu = 0, nv = 0;     // logarithms of width and height
    bool levels = false;    // its MIP levels follow it
    int wrap_u = 0, wrap_v = 0;   // beyond its sides (format.hpp, WRAP_REPEAT ..)
    int format = TEX_565;   // what a texel's word is
    int last_level() const { return nu > nv ? nu : nv; }
};
uint32_t morton_offset(int turns, uint32_t u, uint32_t v);
uint32_t level_start(int nu, int nv, int level);
uint32_t texel_offset(int nu, int nv, int level, uint32_t u, uint32_t v);
uint32_t texture_words(int nu, int nv, bool levels);   // how many words it takes

// The addresses of the texels that make the colour at u, v in a level
// (upper left, upper right, lower left, lower right; one without filtering),
// and the fractions to blend them by.
struct Around {
    std::array<uint32_t, 4> addr;
    int count;
    int fu, fv;
};
Around texels_around(const Texture& tex, bool filter, int u, int v, int level);

// The texture's colour and alpha there; the filter treats all four alike. `read` gives the memory word at an address.
template <class Read>
Rgba texel(const Texture& tex, bool filter, int u, int v, int level, Read&& read) {
    Around a = texels_around(tex, filter, u, v, level);
    if (a.count == 1) return expand(tex.format, read(a.addr[0]));
    Rgba t[4];
    for (int i = 0; i < 4; i++) t[i] = expand(tex.format, read(a.addr[i]));
    auto blend = [&](int Rgba::*ch) {
        int upper = t[0].*ch * 16 + (t[1].*ch - t[0].*ch) * a.fu;   // sixteenths
        int lower = t[2].*ch * 16 + (t[3].*ch - t[2].*ch) * a.fu;
        return (upper * 16 + (lower - upper) * a.fv + 128) >> 8;
    };
    return {{blend(&Rgba::r), blend(&Rgba::g), blend(&Rgba::b)}, blend(&Rgba::a)};
}

}  // namespace pvr
