#include "pixel.hpp"

#include <algorithm>
#include <bit>

namespace pvr {

namespace {
const int BAYER[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
}

Rgb expand565(uint16_t word) {
    int r = word >> 11, g = (word >> 5) & 0x3F, b = word & 0x1F;
    return {r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2};
}

Rgba expand(int format, uint16_t word) {
    // The upper bits once more below the lowest: 0 stays 0, all ones become 255.
    auto five = [](int c) { return c << 3 | c >> 2; };
    if (format == TEX_1555) return {{five(word >> 10 & 31), five(word >> 5 & 31), five(word & 31)}, word >> 15 ? 255 : 0};
    if (format == TEX_4444) return {{(word >> 8 & 15) * 17, (word >> 4 & 15) * 17, (word & 15) * 17}, (word >> 12) * 17};
    return {expand565(word), 255};
}

uint16_t to565(Rgb c, int x, int y, bool dither) {
    if (dither) {
        int t = BAYER[y & 3][x & 3];
        c = {c.r - (c.r >> 5) + (t >> 1), c.g - (c.g >> 6) + (t >> 2), c.b - (c.b >> 5) + (t >> 1)};
    }
    return uint16_t((c.r >> 3) << 11 | (c.g >> 2) << 5 | (c.b >> 3));
}

Rgb over(int blend, int alpha, Rgb s, Rgb d) {
    int w = alpha + (alpha >> 7);
    auto channel = [&](int from, int there) {
        switch (blend) {
            case BLEND_ADD: return std::min(there + (from * w >> 8), 255);
            case BLEND_ALPHA: return there + ((from - there) * w >> 8);
            case BLEND_MODULATE: return there * (from + 1) >> 8;
            case BLEND_MODULATE2: return std::min(there * (from + 1) >> 7, 255);
            case BLEND_SIGNED: return std::clamp(there + from - 128, 0, 255);
            default: return from;
        }
    };
    return {channel(s.r, d.r), channel(s.g, d.g), channel(s.b, d.b)};
}

Rgb combine(int mode, Rgba t, Rgb c) {
    switch (mode) {
        case COMBINE_MODULATE: return over(BLEND_MODULATE, 255, c, t);
        case COMBINE_MODULATE2: return over(BLEND_MODULATE2, 255, c, t);
        case COMBINE_ADD: return over(BLEND_ADD, 255, c, t);
        case COMBINE_SIGNED: return over(BLEND_SIGNED, 255, c, t);
        case COMBINE_DECAL: return over(BLEND_ALPHA, t.a, t, c);
        default: return t;
    }
}

int fog_weight(const FogTable& table, int depth) {
    int i = depth >> 10;
    int here = table[i], after = table[std::min(i + 1, 63)];
    int amount = here + (((after - here) * ((depth >> 2) & 0xFF)) >> 8);
    return amount + (amount >> 7);
}

int leading_zeros(uint32_t q) { return std::min(std::countl_zero(q), 31); }

int reciprocal(int mantissa) { return int((uint32_t(1) << 31) / uint32_t(0x8000 | mantissa)); }

TexCoord perspective(uint32_t s, uint32_t t, uint32_t q) {
    int n = leading_zeros(q);
    int r = reciprocal(int(((uint64_t(q) << n) >> 16) & 0x7FFF));
    auto divide = [&](uint32_t value) {
        int64_t window = ((int64_t(int32_t(value)) << n) >> 15) & 0x3FFFF;   // 18 bits, signed
        window -= (window & 0x20000) << 1;
        return int((window * r) >> 16);
    };
    return {divide(s), divide(t)};
}

int perspective_channel(uint32_t c, uint32_t q) { return std::clamp((perspective(c, 0, q).u + 128) >> 8, 0, 255); }

int mip_lod(uint32_t q, uint16_t base) {
    int n = leading_zeros(q);
    return int16_t(base) + 32 * n - int(((uint64_t(q) << n) >> 26) & 31);
}

int mip_level(uint32_t q, uint16_t base, int last) { return std::min(std::max(mip_lod(q, base) >> 4, 0), last); }

Levels mip_levels(uint32_t q, uint16_t base, int last) {
    int lod = mip_lod(q, base);
    if (lod < 0) return {0, 0, 0};
    if (lod >> 4 >= last) return {last, last, 0};
    return {lod >> 4, (lod >> 4) + 1, lod & 15};
}

uint32_t morton_offset(int turns, uint32_t u, uint32_t v) {
    uint32_t low = (uint32_t(1) << turns) - 1, at = 0;
    for (int bit = 0; bit < turns; bit++)
        at |= ((u >> bit) & 1) << (2 * bit) | ((v >> bit) & 1) << (2 * bit + 1);
    (void)low;
    return at | ((u | v) >> turns) << (2 * turns);
}

uint32_t level_start(int nu, int nv, int level) {
    uint32_t start = 0;
    for (int before = 0; before < level; before++) start += uint32_t(1) << (std::max(nu - before, 0) + std::max(nv - before, 0));
    return start;
}

uint32_t texel_offset(int nu, int nv, int level, uint32_t u, uint32_t v) {
    int ku = std::max(nu - level, 0), kv = std::max(nv - level, 0);
    return level_start(nu, nv, level) + morton_offset(std::min(ku, kv), u, v);
}

uint32_t texture_words(int nu, int nv, bool levels) {
    return levels ? level_start(nu, nv, std::max(nu, nv) + 1) : uint32_t(1) << (nu + nv);
}

// Where in a level 1 << k texels wide the texel is that is seen at `at`, which may lie beyond its sides.
static int wrapped(int at, int k, int wrap) {
    int size = 1 << k;
    if (wrap == WRAP_CLAMP) return std::clamp(at, 0, size - 1);
    if (wrap == WRAP_MIRROR) {
        int in_two = at & (2 * size - 1);
        return in_two < size ? in_two : 2 * size - 1 - in_two;
    }
    return at & (size - 1);
}

Around texels_around(const Texture& tex, bool filter, int u, int v, int level) {
    int ku = std::max(tex.nu - level, 0), kv = std::max(tex.nv - level, 0);
    u >>= level;   // in sixteenths of this level's texels
    v >>= level;
    Around a{};
    if (filter) {
        u -= 8;    // from the texels' corners to their centres
        v -= 8;
        a.fu = u & 15;
        a.fv = v & 15;
    }
    int u0 = wrapped(u >> 4, ku, tex.wrap_u), v0 = wrapped(v >> 4, kv, tex.wrap_v);
    int u1 = wrapped((u >> 4) + 1, ku, tex.wrap_u), v1 = wrapped((v >> 4) + 1, kv, tex.wrap_v);
    auto at = [&](int x, int y) { return (tex.base + texel_offset(tex.nu, tex.nv, level, uint32_t(x), uint32_t(y))) & 0xFFFFFF; };
    a.addr = {at(u0, v0), at(u1, v0), at(u0, v1), at(u1, v1)};
    a.count = filter ? 4 : 1;
    return a;
}

}  // namespace pvr
