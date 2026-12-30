#include "indexed.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <stdexcept>

namespace pvr {

namespace {

__extension__ typedef __int128 Wide;

// ---- words ---------------------------------------------------------------------

// Fields of up to 32 bits, the first in the lowest bits, into whole words.
struct Packer {
    std::vector<uint16_t>& out;
    uint64_t held = 0;
    int bits = 0;
    void put(uint32_t value, int width) {
        held |= uint64_t(value & (width == 32 ? 0xFFFFFFFFu : (1u << width) - 1)) << bits;
        bits += width;
        while (bits >= 16) {
            out.push_back(uint16_t(held));
            held >>= 16;
            bits -= 16;
        }
    }
};

struct Unpacker {
    const std::vector<uint16_t>& in;
    size_t at = 0;
    uint64_t held = 0;
    int bits = 0;
    uint32_t get(int width) {
        while (bits < width) {
            if (at >= in.size()) throw std::invalid_argument("a frame's words end too soon");
            held |= uint64_t(in[at++]) << bits;
            bits += 16;
        }
        uint32_t value = uint32_t(held & (width == 32 ? 0xFFFFFFFFull : (1ull << width) - 1));
        held >>= width;
        bits -= width;
        return value;
    }
    int32_t get_signed(int width) {
        uint32_t v = get(width);
        return int32_t(v << (32 - width)) >> (32 - width);
    }
};

}  // namespace

bool IndexedFrame::long_vertices() const {
    return std::any_of(vertices.begin(), vertices.end(), [](const IndexedVertex& v) { return v.s2 || v.t2 || v.a != 255; });
}

// A vertex's coordinates for a second material's texture, as s and t are.
static std::array<int32_t, 2> second_pair(const IndexedVertex& v, const IndexedMaterial& two) {
    int by = 1 << two.scale;
    return two.pair ? std::array{v.s2 * 16 * by, v.t2 * 16 * by} : std::array{v.s * by, v.t * by};
}

bool IndexedFrame::fits() const {
    if (vertices.size() > size_t(MAX_VERTICES) || triangles.size() > size_t(MAX_TRIANGLES) ||
        materials.size() > size_t(MAX_MATERIALS) || entries.size() > size_t(MAX_ENTRIES))
        return false;
    for (const IndexedVertex& v : vertices)
        if (v.x < 0 || v.x > COORD_MAX || v.y < 0 || v.y > COORD_MAX || v.z < 0 || v.z > 0xFFFF || v.e < 0 || v.e > 15 ||
            v.q >= 1u << 24 || v.s < -(1 << 23) || v.s >= 1 << 23 || v.t < -(1 << 23) || v.t >= 1 << 23 ||
            v.a < 0 || v.a > 255 || v.s2 < -(1 << 19) || v.s2 >= 1 << 19 || v.t2 < -(1 << 19) || v.t2 >= 1 << 19)
            return false;
    for (const IndexedMaterial& m : materials)
        if (m.lod < -32768 || m.lod > 32767 || m.tex_base >= 1u << 24 || m.depth_bias < -32768 || m.depth_bias > 32767 ||
            m.blend < BLEND_REPLACE || m.blend > BLEND_SIGNED || m.alpha < 0 || m.alpha > 255 || m.wrap_u < WRAP_REPEAT || m.wrap_u > WRAP_MIRROR || m.wrap_v < WRAP_REPEAT || m.wrap_v > WRAP_MIRROR || m.tex_format < TEX_565 || m.tex_format > TEX_4444 ||
            m.alpha_ref < 0 || m.alpha_ref > 255 || (m.alpha_ref && m.depth_func == DEPTH_ALWAYS && !m.no_write) ||
            m.second < 0 || size_t(m.second) >= std::max(materials.size(), size_t(1)) || m.combine < COMBINE_MODULATE || m.combine > COMBINE_TEXTURE || m.pair < 0 || m.pair > 1 || m.scale < 0 || m.scale > 3)
            return false;
    for (const IndexedTriangle& t : triangles) {        // a second texture's coordinates, with their factor
        if (t.material >= materials.size() || !materials[t.material].second) continue;
        const IndexedMaterial& two = materials[size_t(materials[t.material].second)];
        for (uint16_t n : t.v)
            for (int32_t c : second_pair(vertices.at(n), two))
                if (c < -(1 << 23) || c >= 1 << 23) return false;
    }
    return true;
}

size_t IndexedFrame::words() const {
    return 4 + vertices.size() * size_t(POSITION_WORDS + (long_vertices() ? ATTRIBUTE_WORDS_LONG : ATTRIBUTE_WORDS)) + triangles.size() * size_t(TRIANGLE_WORDS) +
           materials.size() * size_t(MATERIAL_WORDS) + offset.size() + entries.size();
}

std::vector<uint16_t> IndexedFrame::pack() const {
    if (!fits()) throw std::invalid_argument("a frame beyond the format's limits");
    std::vector<uint16_t> w;
    w.reserve(words());
    Packer p{w};
    const bool longer = long_vertices();
    p.put(uint32_t(vertices.size()) | uint32_t(longer) << 15, 16);
    p.put(uint32_t(triangles.size()), 16);
    p.put(uint32_t(materials.size()), 16);
    p.put(uint32_t(entries.size()), 16);
    for (const IndexedVertex& v : vertices) {
        p.put(uint32_t(v.x), 14), p.put(uint32_t(v.y), 14), p.put(uint32_t(v.z), 16), p.put(uint32_t(v.e), 4);
    }
    for (const IndexedVertex& v : vertices) {
        p.put(v.q, 24), p.put(uint32_t(v.s), 24), p.put(uint32_t(v.t), 24);
        p.put(uint32_t(v.r), 8), p.put(uint32_t(v.g), 8), p.put(uint32_t(v.b), 8);
        if (longer) p.put(uint32_t(v.s2), 20), p.put(uint32_t(v.t2), 20), p.put(uint32_t(v.a), 8);
    }
    for (const IndexedTriangle& t : triangles) {
        p.put(t.v[0], 12), p.put(t.material & 15u, 4);
        p.put(t.v[1], 12), p.put(uint32_t(t.material >> 4), 4);
        p.put(t.v[2], 12), p.put(0, 4);
    }
    for (const IndexedMaterial& m : materials) {
        p.put(uint32_t(m.texture) | uint32_t(m.filter) << 1 | uint32_t(m.mip) << 2 | uint32_t(m.trilinear) << 3 |
                  uint32_t(m.fog) << 4 | uint32_t(m.dither) << 5 | uint32_t(m.depth_func & 1) << 6 | uint32_t(m.no_write) << 7 |
                  uint32_t(m.tex_levels) << 8 | uint32_t(m.persp_color) << 9 | uint32_t(m.cull) << 10 |
                  uint32_t(m.depth_func >> 1 & 1) << 12,
              16);
        p.put(uint32_t(m.lod), 16);
        p.put(m.tex_base, 24), p.put(uint32_t(m.tex_nu), 4), p.put(uint32_t(m.tex_nv), 4);
        p.put(uint32_t(m.wrap_u) | uint32_t(m.wrap_v) << 2 | uint32_t(m.tex_format) << 4 | uint32_t(m.pair) << 6 | uint32_t(m.scale) << 7 | uint32_t(m.color_last) << 9, 16);
        p.put(uint32_t(m.depth_bias), 16);
        p.put(uint32_t(m.blend) | uint32_t(m.combine) << 3 | uint32_t(m.no_tex_alpha) << 6 | uint32_t(m.no_vtx_alpha) << 7 | uint32_t(m.alpha) << 8, 16);
        p.put(uint32_t(m.alpha_ref) | uint32_t(m.second) << 8, 16);
    }
    for (uint32_t o : offset) p.put(o, 16);
    for (uint16_t e : entries) p.put(e, 16);
    return w;
}

IndexedFrame IndexedFrame::unpack(const std::vector<uint16_t>& words) {
    Unpacker u{words};
    IndexedFrame f;
    const uint32_t vertices = u.get(16);
    const bool longer = vertices >> 15;
    f.vertices.resize(vertices & 0x7FFF);
    f.triangles.resize(u.get(16));
    f.materials.resize(u.get(16));
    f.entries.resize(u.get(16));
    for (IndexedVertex& v : f.vertices) v.x = int(u.get(14)), v.y = int(u.get(14)), v.z = int(u.get(16)), v.e = int(u.get(4));
    for (IndexedVertex& v : f.vertices) {
        v.q = u.get(24), v.s = u.get_signed(24), v.t = u.get_signed(24);
        v.r = int(u.get(8)), v.g = int(u.get(8)), v.b = int(u.get(8));
        if (longer) v.s2 = u.get_signed(20), v.t2 = u.get_signed(20), v.a = int(u.get(8));
    }
    for (IndexedTriangle& t : f.triangles) {
        uint32_t low, high;
        t.v[0] = uint16_t(u.get(12)), low = u.get(4);
        t.v[1] = uint16_t(u.get(12)), high = u.get(4);
        t.v[2] = uint16_t(u.get(12)), u.get(4);
        t.material = uint8_t(high << 4 | low);
    }
    for (IndexedMaterial& m : f.materials) {
        uint32_t w = u.get(16);
        m.texture = w & 1, m.filter = w >> 1 & 1, m.mip = w >> 2 & 1, m.trilinear = w >> 3 & 1, m.fog = w >> 4 & 1;
        m.dither = w >> 5 & 1, m.depth_func = int((w >> 6 & 1) | (w >> 12 & 1) << 1), m.no_write = w >> 7 & 1, m.tex_levels = w >> 8 & 1, m.persp_color = w >> 9 & 1;
        m.cull = int(w >> 10 & 3);
        m.lod = u.get_signed(16);
        m.tex_base = u.get(24), m.tex_nu = int(u.get(4)), m.tex_nv = int(u.get(4));
        w = u.get(16);
        m.wrap_u = int(w & 3), m.wrap_v = int(w >> 2 & 3), m.tex_format = int(w >> 4 & 3), m.pair = int(w >> 6 & 1), m.scale = int(w >> 7 & 3), m.color_last = w >> 9 & 1;
        m.depth_bias = u.get_signed(16);
        w = u.get(16);
        m.blend = int(w & 7), m.combine = int(w >> 3 & 7), m.no_tex_alpha = w >> 6 & 1, m.no_vtx_alpha = w >> 7 & 1, m.alpha = int(w >> 8);
        w = u.get(16);
        m.alpha_ref = int(w & 255), m.second = int(w >> 8);
    }
    for (uint32_t& o : f.offset) o = u.get(16);
    for (uint16_t& e : f.entries) e = uint16_t(u.get(16));
    return f;
}

// ---- the board's set-up -----------------------------------------------------------

namespace {

// 16 log2(1 + (i + 1/2) / 16), rounded.
const int LOG_TABLE[16] = {1, 2, 3, 5, 6, 7, 8, 9, 10, 11, 12, 13, 13, 14, 15, 16};

// The MIP word is 16 log2 of the length (below) plus this: 16 (12 + log2 3 + 0.5 - 0.086) - 32 (31 + log2 3),
// which is what setup.cpp's sums come to with the vertices' sums in place of their means.
const int MIP_CONSTANT = -819;

// p / 2^k, rounded to the nearest; k may be below 0.
Wide shifted(Wide p, int k) { return k > 0 ? (p + (Wide(1) << (k - 1))) >> k : p << -k; }

struct Plane {
    uint32_t start, step_x, step_y;
    double error[2];   // how far it is from v1 and v2 there, in the plane's units
};

}  // namespace

std::optional<Record> board_setup(const IndexedFrame& frame, size_t n, IndexedStats* stats) {
    const IndexedTriangle& tri = frame.triangles[n];
    const IndexedMaterial& m = frame.materials[tri.material];
    IndexedVertex c[3] = {frame.vertices[tri.v[0]], frame.vertices[tri.v[1]], frame.vertices[tri.v[2]]};
    for (IndexedVertex& v : c) v.z = biased(v.z, m.depth_bias);

    // The edges first: their constants add up to twice the area, and its sign
    // says which way round the triangle is.
    auto area2 = [&] {
        return int64_t(c[1].x - c[0].x) * (c[2].y - c[0].y) - int64_t(c[2].x - c[0].x) * (c[1].y - c[0].y);
    };
    int64_t area = area2();
    if (area == 0) return std::nullopt;
    if ((area < 0 && m.cull == CULL_NEGATIVE) || (area > 0 && m.cull == CULL_POSITIVE)) return std::nullopt;
    if (area < 0) {
        std::swap(c[1], c[2]);
        area = -area;
    }

    int xlo = std::min({c[0].x, c[1].x, c[2].x}), xhi = std::max({c[0].x, c[1].x, c[2].x});
    int ylo = std::min({c[0].y, c[1].y, c[2].y}), yhi = std::max({c[0].y, c[1].y, c[2].y});
    int xmin = std::max((xlo - 8 + 15) >> 4, 0), xmax = std::min((xhi - 8) >> 4, SCREEN_W - 1);
    int ymin = std::max((ylo - 8 + 15) >> 4, 0), ymax = std::min((yhi - 8) >> 4, SCREEN_H - 1);
    if (xmin > xmax || ymin > ymax) return std::nullopt;

    Record r;
    r.geom[0] = uint32_t(xmin) | uint32_t(xmax) << 16;
    r.geom[1] = uint32_t(ymin) | uint32_t(ymax) << 16 | Record::depth_bits(m.depth_func) | uint32_t(m.no_write) << 29 | uint32_t(m.alpha_ref > 0) << 27;
    for (int i = 0; i < 3; i++) {
        const IndexedVertex &p = c[i], &q = c[(i + 1) % 3];
        int a = p.y - q.y, b = q.x - p.x;
        int64_t cc = int64_t(p.x) * q.y - int64_t(q.x) * p.y;
        bool left_or_top = a > 0 || (a == 0 && b > 0);
        int64_t e0 = int64_t(a) * 8 + int64_t(b) * 8 + cc - (left_or_top ? 0 : 1);
        r.geom[2 + 2 * i] = uint32_t(int32_t(e0));
        r.geom[3 + 2 * i] = (uint32_t(a) & 0xFFFF) | (uint32_t(b) & 0xFFFF) << 16;
    }

    // 1 / area as a 17-bit number and a shift: area is about top * 2^(16 - zeros), and recip is 2^31 / top.
    int zeros = std::countl_zero(uint32_t(area));
    int recip = reciprocal(int(((uint32_t(area) << zeros) >> 16) & 0x7FFF));
    int dx1 = c[1].x - c[0].x, dx2 = c[2].x - c[0].x, dy1 = c[1].y - c[0].y, dy2 = c[2].y - c[0].y;
    // `fraction` is 16 for a plane in 16.16 (with half a unit added to the start), 0 for whole numbers.
    auto plane = [&](int64_t v0, int64_t v1, int64_t v2, int fraction) {
        int64_t d1 = v1 - v0, d2 = v2 - v0;
        int64_t across = d1 * dy2 - d2 * dy1, down = d2 * dx1 - d1 * dx2;
        // across / area for a sixteenth of a pixel, times 16 for a pixel, times 2^fraction.
        int back = 47 - zeros - 4 - fraction;
        Plane p;
        // A step can be beyond 32 bits (a triangle thinner than a pixel). Its low 32 bits are kept, and that is
        // enough at whole pixels; the way from the vertex to a pixel's centre is in sixteenths, so the start
        // takes four bits more of each step.
        Wide sx = shifted(Wide(across) * recip, back), sy = shifted(Wide(down) * recip, back);
        p.step_x = uint32_t(sx), p.step_y = uint32_t(sy);
        uint32_t half = fraction ? 1u << (fraction - 1) : 0;
        p.start = uint32_t(uint64_t(v0) << fraction) + half + uint32_t((sx * (8 - c[0].x) + sy * (8 - c[0].y)) >> 4);
        const int64_t v[3] = {v0, v1, v2};
        for (int k = 1; k < 3; k++)
            p.error[k - 1] = (double(sx) * (c[k].x - c[0].x) + double(sy) * (c[k].y - c[0].y)) / 16 / double(1u << fraction) -
                             double(v[k] - v0);
        return p;
    };
    auto store = [](const Plane& p, uint32_t* out) { out[0] = p.start, out[1] = p.step_x, out[2] = p.step_y; };

    Plane depth = plane(c[0].z, c[1].z, c[2].z, 16);
    store(depth, &r.geom[8]);
    if (stats)
        for (double e : depth.error) {
            stats->depth_error_max = std::max(stats->depth_error_max, std::abs(e));
            stats->depth_error_sum += std::abs(e);
            stats->depth_errors++;
        }

    r.shade[20] = Record::blend_bits(m.blend) | uint32_t(m.alpha) << 8 | uint32_t(m.alpha_ref) << 16 | Record::end_bits(m.depth_func, m.no_write) |
                  Record::alpha_bits(m.no_tex_alpha, m.no_vtx_alpha) << 6;
    uint32_t mode = uint32_t(m.fog) << 20 | uint32_t(m.dither) << 21;
    // Q, S and T on one scale: the nearest vertex's.
    const int nearest = std::min({c[0].e, c[1].e, c[2].e});
    int64_t q[3];
    const bool persp_alpha = m.persp_color && (c[0].a & c[1].a & c[2].a) != 255;
    if (m.texture || m.second || m.persp_color) {
        for (int i = 0; i < 3; i++) q[i] = int64_t(uint64_t(c[i].q) << 7 >> (c[i].e - nearest));
        Plane pq = plane(q[0], q[1], q[2], 0);
        store(pq, &r.shade[15]);

        // One texture, from the vertices' s and t: its planes to `out`, its modes and where it is.
        auto texture = [&](const IndexedMaterial& m, const std::array<std::array<int32_t, 2>, 3>& st, uint32_t* out, uint32_t& modes, uint32_t& where) {
            int64_t s[3], t[3];
            for (size_t i = 0; i < 3; i++) {
                int by = c[i].e - nearest;
                s[i] = (int64_t(st[i][0]) * 128) >> by;
                t[i] = (int64_t(st[i][1]) * 128) >> by;
            }
            Plane ps = plane(s[0], s[1], s[2], 0), pt = plane(t[0], t[1], t[2], 0);
            store(ps, out), store(pt, out + 3);
            if (stats)
                for (int k = 1; k < 3; k++) {
                    double qk = double(q[k]) + pq.error[k - 1];
                    if (q[k] <= 0 || qk <= 0) continue;
                    for (auto [value, error] : {std::pair{s[k], ps.error[k - 1]}, std::pair{t[k], pt.error[k - 1]}}) {
                        double off = std::abs(4096 * ((double(value) + error) / qk - double(value) / double(q[k])));
                        stats->texel_error_max = std::max(stats->texel_error_max, off);
                        stats->texel_error_sum += off;
                        stats->texel_errors++;
                    }
                }

            int base = m.lod;
            if (m.mip && m.tex_levels) {       // else `lod` is the fixed level, or there is but one
                int64_t s3 = s[0] + s[1] + s[2], t3 = t[0] + t[1] + t[2], q3 = q[0] + q[1] + q[2];
                Wide most = 0;
                for (int way = 0; way < 2; way++) {
                    int64_t ss = int32_t(way ? ps.step_y : ps.step_x), ts = int32_t(way ? pt.step_y : pt.step_x),
                            qs = int32_t(way ? pq.step_y : pq.step_x);
                    Wide gu = Wide(ss) * q3 - Wide(s3) * qs, gv = Wide(ts) * q3 - Wide(t3) * qs;
                    if (gu < 0) gu = -gu;
                    if (gv < 0) gv = -gv;
                    Wide larger = std::max(gu, gv), smaller = std::min(gu, gv);
                    most = std::max({most, larger, larger - (larger >> 3) + (smaller >> 1)});
                }
                if (most == 0) {
                    base = -32768;
                } else {
                    int first = 0;
                    for (Wide v = most; v > 1; v >>= 1) first++;
                    int below = int((first >= 4 ? most >> (first - 4) : most << (4 - first)) & 15);
                    base = std::clamp(16 * first + LOG_TABLE[below] + MIP_CONSTANT + m.lod, -32768, 32767);
                }
            }
            modes = (uint32_t(base) & 0xFFFF) | 1u << 16 | uint32_t(m.filter) << 17 | uint32_t(m.mip) << 18 | uint32_t(m.trilinear) << 19 |
                    uint32_t(m.tex_levels) << 22 | uint32_t(m.wrap_u) << 23 | uint32_t(m.wrap_v) << 25 | uint32_t(m.tex_format) << 27;
            where = (m.tex_base & 0xFFFFFF) | uint32_t(m.tex_nu) << 24 | uint32_t(m.tex_nv) << 28;
        };
        uint32_t modes = 0;
        if (m.texture) texture(m, {{{c[0].s, c[0].t}, {c[1].s, c[1].t}, {c[2].s, c[2].t}}}, &r.shade[9], modes, r.shade[19]);
        mode |= modes;
        if (m.second) {
            const IndexedMaterial& two = frame.materials[size_t(m.second)];
            texture(two, {second_pair(c[0], two), second_pair(c[1], two), second_pair(c[2], two)}, &r.shade[21], r.shade[27], r.shade[28]);
            r.shade[29] = uint32_t(two.blend) | uint32_t(two.alpha) << 3 | 1u << 11 | Record::alpha_bits(two.no_tex_alpha, two.no_vtx_alpha) << 16;
        }
    }
    auto channel = [&](int IndexedVertex::*of, bool in_perspective, uint32_t* out) {
        int64_t v[3];
        for (int i = 0; i < 3; i++) v[i] = in_perspective ? (c[i].*of * q[i] + 128) >> 8 : c[i].*of;
        store(plane(v[0], v[1], v[2], in_perspective ? 0 : 16), out);
    };
    channel(&IndexedVertex::r, m.persp_color, &r.shade[0]), channel(&IndexedVertex::g, m.persp_color, &r.shade[3]), channel(&IndexedVertex::b, m.persp_color, &r.shade[6]);
    channel(&IndexedVertex::a, persp_alpha, &r.shade[30]);
    r.shade[29] |= Record::combine_bits(m.combine, m.color_last) | Record::persp_bits(m.persp_color, persp_alpha);
    r.shade[18] = mode;
    return r;
}

// ---- the PC's part ----------------------------------------------------------------

namespace {

// Can a pixel of the tile be inside? Each edge function at the pixel of the
// bounding box's part in the tile where it is largest. Never says no to a
// tile with a pixel of the triangle in it.
bool may_touch(const Record& r, int tx, int ty) {
    int x0 = std::max(r.xmin(), TILE * tx), x1 = std::min(r.xmax(), TILE * tx + TILE - 1);
    int y0 = std::max(r.ymin(), TILE * ty), y1 = std::min(r.ymax(), TILE * ty + TILE - 1);
    for (int i = 0; i < 3; i++) {
        int64_t e = int64_t(r.e0(i)) + int64_t(16 * r.a(i)) * (r.a(i) > 0 ? x1 : x0) + int64_t(16 * r.b(i)) * (r.b(i) > 0 ? y1 : y0);
        if (e < 0) return false;
    }
    return true;
}

}  // namespace

namespace {

// The number of a material as the board has it, added to the frame if it is new. `with_alpha`: something uses the vertices' alpha.
using MaterialNumbers = std::map<IndexedMaterial, uint8_t>;
uint8_t add_material(IndexedFrame& f, MaterialNumbers& numbers, const Material& look, bool translucent, bool& with_alpha) {
    IndexedMaterial m;
    with_alpha = false;                      // something uses the vertices' alpha
    m.fog = look.fog, m.dither = look.dither, m.depth_func = look.depth_func, m.depth_bias = look.depth_bias, m.no_write = !look.depth_write;
    if (translucent) {
        m.blend = look.blend, m.alpha_ref = look.alpha_ref;
        if (m.blend == BLEND_ADD || m.blend == BLEND_ALPHA || m.alpha_ref)                         // the others do not use it
            m.alpha = look.alpha, m.no_tex_alpha = look.no_tex_alpha, m.no_vtx_alpha = look.no_vtx_alpha, with_alpha = !look.no_vtx_alpha;
    }
    m.persp_color = look.persp_color;
    if (look.texture) m.combine = look.combine, m.color_last = look.color_last && look.second;
    auto texture_of = [](IndexedMaterial& m, const Material& look) {
        m.texture = true, m.filter = look.filter, m.mip = look.mip, m.trilinear = look.trilinear;
        m.tex_levels = look.tex.levels, m.tex_base = look.tex.base, m.tex_nu = look.tex.nu, m.tex_nv = look.tex.nv;
        m.wrap_u = look.wrap_u, m.wrap_v = look.wrap_v, m.tex_format = look.tex.format;
        m.lod = look.mip ? int(std::lround(16 * look.mip_bias)) : 16 * look.level;
    };
    if (look.texture) texture_of(m, look);
    if (look.second) {
        IndexedMaterial two;
        texture_of(two, *look.second);
        two.blend = look.second->blend, two.pair = look.second->pair, two.scale = look.second->scale;
        if (two.blend == BLEND_ADD || two.blend == BLEND_ALPHA) {
            two.alpha = look.second->alpha, two.no_tex_alpha = look.second->no_tex_alpha, two.no_vtx_alpha = look.second->no_vtx_alpha;
            with_alpha |= !two.no_vtx_alpha;
        }
        if (f.materials.empty()) f.materials.push_back({});       // number 0 says that there is none
        auto [at, added] = numbers.try_emplace(two, uint8_t(f.materials.size()));
        if (added) f.materials.push_back(two);
        m.second = at->second;
    }
    auto [mat, new_material] = numbers.try_emplace(m, uint8_t(f.materials.size()));
    if (new_material) f.materials.push_back(m);
    return mat->second;
}

// A vertex as the board has it; `nearest` is the largest 1 / w of the frame.
IndexedVertex indexed_vertex(const FixedVertex& p, const Material& look, bool with_alpha, double nearest) {
    IndexedVertex v;
    v.x = p.x, v.y = p.y, v.z = p.z, v.r = p.r, v.g = p.g, v.b = p.b, v.a = with_alpha ? p.a : 255;
    if (look.texture || look.second || look.persp_color) {
        int exponent;
        double mantissa = std::frexp(p.iw / nearest, &exponent);   // 1/2 .. 1, times 2^exponent
        int64_t q = std::llround(mantissa * 16777216.0);
        if (q == 1 << 24) q >>= 1, exponent++;
        v.e = 1 - exponent;
        if (v.e > 15) q = std::max<int64_t>(q >> std::min(v.e - 15, 24), 1), v.e = 15;
        v.q = uint32_t(q);
        auto whole = [&](double over_w, double unit, double limit) {
            return int32_t(std::clamp(std::round(over_w / p.iw * double(q) / 4096 / unit), -limit, limit));
        };
        if (look.texture || (look.second && !look.second->pair)) v.s = whole(p.uw, 1, (1 << 23) - 1), v.t = whole(p.vw, 1, (1 << 23) - 1);
        if (look.second && look.second->pair) v.s2 = whole(p.uw2, 16, (1 << 19) - 1), v.t2 = whole(p.vw2, 16, (1 << 19) - 1);
    }
    return v;
}

}  // namespace

void make_lists(IndexedFrame& f, const std::vector<bool>& translucent, bool exact) {
    // The board's own set-up says where a triangle is.
    std::array<std::vector<uint16_t>, TILES> lists;
    for (size_t n = 0; n < f.triangles.size(); n++) {
        auto r = board_setup(f, n);
        if (!r) continue;
        for (int ty = r->ymin() / TILE; ty <= r->ymax() / TILE; ty++)
            for (int tx = r->xmin() / TILE; tx <= r->xmax() / TILE; tx++)
                if (!exact || may_touch(*r, tx, ty))
                    lists[size_t(ty * TILES_X + tx)].push_back(uint16_t(n) | (translucent[n] ? ENTRY_TRANSLUCENT : 0));
    }
    f.entries.clear();
    for (int tile = 0; tile < TILES; tile++) {
        // The opaque ones first.
        std::stable_partition(lists[size_t(tile)].begin(), lists[size_t(tile)].end(), [](uint16_t e) { return !(e & ENTRY_TRANSLUCENT); });
        f.offset[size_t(tile)] = uint32_t(f.entries.size());
        f.entries.insert(f.entries.end(), lists[size_t(tile)].begin(), lists[size_t(tile)].end());
    }
    f.offset[TILES] = uint32_t(f.entries.size());
}

IndexedFrame build_indexed(const std::vector<Record>& pb, const SourceLog& log, const BuildOptions& options) {
    std::vector<const Source*> sources;
    for (const Record& r : pb) {
        sources.push_back(log.find(r));
        if (!sources.back()) throw std::invalid_argument("a record that submit() did not log");
    }
    return build_indexed(sources, options);
}

IndexedFrame build_indexed(const std::vector<const Source*>& sources, const BuildOptions& options) {
    IndexedFrame f;
    std::vector<bool> translucent;
    double nearest = 0;   // the largest 1 / w of the frame
    for (const Source* s : sources) {
        translucent.push_back(s->translucent);
        if (s->material.texture || s->material.second || s->material.persp_color)
            for (const FixedVertex& v : s->v) nearest = std::max(nearest, v.iw);
    }

    std::map<IndexedVertex, uint16_t> vertex_at;
    MaterialNumbers numbers;
    for (const Source* s : sources) {
        bool with_alpha;
        IndexedTriangle t;
        t.material = add_material(f, numbers, s->material, s->translucent, with_alpha);
        for (size_t k = 0; k < 3; k++) {
            auto [at, new_vertex] = vertex_at.try_emplace(indexed_vertex(s->v[k], s->material, with_alpha, nearest), uint16_t(f.vertices.size()));
            if (new_vertex) f.vertices.push_back(at->first);
            t.v[k] = at->second;
        }
        f.triangles.push_back(t);
    }
    make_lists(f, translucent, options.exact);

    if (options.by_tile) {
        std::vector<int> number(f.vertices.size(), -1);
        std::vector<IndexedVertex> ordered;
        auto place = [&](uint16_t& v) {
            if (number[v] < 0) {
                number[v] = int(ordered.size());
                ordered.push_back(f.vertices[v]);
            }
        };
        for (uint16_t e : f.entries)
            for (uint16_t& v : f.triangles[e & 0xFFF].v) place(v);
        for (IndexedTriangle& t : f.triangles)
            for (uint16_t& v : t.v) place(v);   // those of triangles in no list
        for (IndexedTriangle& t : f.triangles)
            for (uint16_t& v : t.v) v = uint16_t(number[v]);
        f.vertices = std::move(ordered);
    }
    return f;
}

// ---- batches -----------------------------------------------------------------------

namespace {

// What a batch has of the frame's vertices, triangles or materials, with their numbers in it.
struct Taken {
    std::vector<int> number, taken;
    explicit Taken(size_t n) : number(n, -1) {}
    int add(int n) {
        if (number[size_t(n)] < 0) number[size_t(n)] = int(taken.size()), taken.push_back(n);
        return number[size_t(n)];
    }
    // Without the last ones, so that `count` are left.
    void back_to(size_t count) {
        for (; taken.size() > count; taken.pop_back()) number[size_t(taken.back())] = -1;
    }
    int size() const { return int(taken.size()); }
};

}  // namespace

std::vector<Batch> cut(const IndexedFrame& f, bool columns, const CutLimits& limits) {
    std::vector<Batch> out;
    for (int begin = 0; begin < TILES;) {
        Taken vertices(f.vertices.size()), triangles(f.triangles.size()), materials(f.materials.size());
        if (!f.materials.empty()) materials.add(0);        // as a second one, number 0 says that there is none
        int entries = 0, end = begin;
        for (; end < TILES; end++) {
            const size_t tile = size_t(TileRun::tile_at(end, columns));
            const int v = vertices.size(), t = triangles.size(), m = materials.size(), more = int(f.offset[tile + 1] - f.offset[tile]);
            for (uint32_t i = f.offset[tile]; i < f.offset[tile + 1]; i++) {
                const int n = f.entries[i] & 0xFFF;
                triangles.add(n);
                for (uint16_t each : f.triangles.at(size_t(n)).v) vertices.add(each);
                const int look = f.triangles[size_t(n)].material;
                materials.add(look);
                materials.add(f.materials[size_t(look)].second);
            }
            entries += more;
            if (vertices.size() <= limits.vertices && triangles.size() <= limits.triangles && materials.size() <= limits.materials && entries <= limits.entries) continue;
            if (end == begin) throw std::invalid_argument("a tile alone is more than a batch can have");
            vertices.back_to(size_t(v)), triangles.back_to(size_t(t)), materials.back_to(size_t(m)), entries -= more;
            break;
        }
        // In the frame's order, not in the order of the tiles: a tile's list then still counts up.
        std::sort(triangles.taken.begin(), triangles.taken.end());
        for (int i = 0; i < triangles.size(); i++) triangles.number[size_t(triangles.taken[size_t(i)])] = i;

        Batch b;
        b.run = {TileRun::tile_at(begin, columns), TileRun::tile_at(end - 1, columns), columns};
        for (int n : vertices.taken) b.frame.vertices.push_back(f.vertices[size_t(n)]);
        for (int n : materials.taken) {
            IndexedMaterial m = f.materials[size_t(n)];
            m.second = m.second ? materials.number[size_t(m.second)] : 0;
            if (m.second < 0) m.second = 0;                // (a second material's own second one means nothing)
            b.frame.materials.push_back(m);
        }
        for (int n : triangles.taken) {
            IndexedTriangle t = f.triangles[size_t(n)];
            for (uint16_t& v : t.v) v = uint16_t(vertices.number[v]);
            t.material = uint8_t(materials.number[t.material]);
            b.frame.triangles.push_back(t);
        }
        for (int tile = 0; tile < TILES; tile++) {
            b.frame.offset[size_t(tile)] = uint32_t(b.frame.entries.size());
            if (!b.run.has(tile)) continue;
            for (uint32_t i = f.offset[size_t(tile)]; i < f.offset[size_t(tile) + 1]; i++)
                b.frame.entries.push_back(uint16_t(triangles.number[f.entries[i] & 0xFFF] | (f.entries[i] & ENTRY_TRANSLUCENT)));
        }
        b.frame.offset[TILES] = uint32_t(b.frame.entries.size());
        out.push_back(std::move(b));
        begin = end;
    }
    return out;
}

// ---- a frame ----------------------------------------------------------------------

std::vector<Record> board_records(const IndexedFrame& frame, Lists* lists_out, IndexedStats* stats, const std::vector<Record>* against);

size_t fitting(const std::vector<Record>& pb, const SourceLog& log) {
    size_t low = 0, high = pb.size();   // `low` triangles fit
    auto fits = [&](size_t count) {
        std::vector<Record> first(pb.begin(), pb.begin() + long(count));
        IndexedFrame f = build_indexed(first, log, {.exact = false, .by_tile = false});
        return f.fits();
    };
    if (fits(high)) return high;
    while (low + 1 < high) {
        size_t middle = (low + high) / 2;
        (fits(middle) ? low : high) = middle;
    }
    return low;
}

IndexedScene build_indexed_scene(std::vector<Record>& pb, const World& world, const SourceLog& log, const BuildOptions& options) {
    IndexedScene scene;
    for (const Pass& pass : world.before) scene.before.push_back({build_indexed(pass.records, log, options), pass.target});
    pb.resize(fitting(pb, log));
    scene.frame = build_indexed(pb, log, options);
    return scene;
}

std::vector<Record> board_records(const IndexedFrame& frame, Lists* lists_out, IndexedStats* stats, const std::vector<Record>* against) {
    IndexedStats local;
    IndexedStats& s = stats ? *stats : local;
    Lists none;
    Lists& lists = lists_out ? *lists_out : none;

    std::vector<Record> pb(frame.triangles.size());
    std::vector<bool> drawn(frame.triangles.size());
    for (size_t n = 0; n < pb.size(); n++) {
        auto r = board_setup(frame, n, stats);
        drawn[n] = bool(r);
        if (r) pb[n] = *r;
        if (r && against && r->textured() && r->mip() && r->tex_levels()) {
            // The two have Q on different scales, and the word goes with the scale: what is compared is the
            // level a pixel gets, at the middle of the bounding box.
            auto lod = [&](const Record& rec) {
                uint32_t x = uint32_t(r->xmin() + r->xmax()) / 2, y = uint32_t(r->ymin() + r->ymax()) / 2;
                return mip_lod(rec.shade[15] + rec.shade[16] * x + rec.shade[17] * y, rec.lod_base());
            };
            int off = std::abs(lod(*r) - lod((*against)[n]));
            s.lod_off_max = std::max(s.lod_off_max, off);
            s.lod_off_sum += off;
            s.lods++;
        }
    }

    for (int tile = 0; tile < TILES; tile++) {
        bool over = false;   // among the translucent entries
        for (uint32_t i = frame.offset[size_t(tile)]; i < frame.offset[size_t(tile) + 1] && i < frame.entries.size(); i++) {
            uint16_t e = frame.entries[i];
            size_t n = e & 0xFFF;
            over |= (e & ENTRY_TRANSLUCENT) != 0;
            // The board passes over an entry that names no triangle, and an opaque one behind a translucent one.
            if (n >= pb.size() || (over && !(e & ENTRY_TRANSLUCENT))) continue;
            s.entries++;
            if (!drawn[n]) {
                s.entries_culled++;
                continue;
            }
            (e & ENTRY_TRANSLUCENT ? lists.translucent : lists.opaque)[size_t(tile)].push_back(uint16_t(n));
        }
    }
    return pb;
}

std::vector<Record> board_records(const IndexedFrame& frame, Lists* lists, IndexedStats* stats) {
    return board_records(frame, lists, stats, nullptr);
}

FrameFile read_frame_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    const std::string data{std::istreambuf_iterator<char>(in), {}};
    size_t at = 4;
    auto take = [&](size_t bytes) {
        if (at + bytes > data.size()) throw std::invalid_argument("the file ends too soon");
        uint32_t v = 0;
        for (size_t i = 0; i < bytes; i++) v |= uint32_t(uint8_t(data[at++])) << (8 * i);
        return v;
    };
    if (data.compare(0, 4, "PVRF") || take(4) != 2) throw std::invalid_argument("no frame file of version 2");
    FrameFile f;
    f.world.background = uint16_t(take(4));
    f.texture_base = take(4);
    const uint32_t texture_words = take(4), batches = take(4);
    if (f.texture_base > 1u << 24 || texture_words > (1u << 24) - f.texture_base) throw std::invalid_argument("textures beyond the memory");
    f.world.mem.resize(f.texture_base + texture_words);
    for (uint32_t i = 0; i < texture_words; i++) f.world.mem[f.texture_base + i] = uint16_t(take(2));
    for (uint32_t n = 0; n < batches; n++) {
        const uint32_t first = take(4), last = take(4), columns = take(4), words = take(4);
        if (first >= uint32_t(TILES) || last >= uint32_t(TILES) || columns > 1) throw std::invalid_argument("a batch of tiles that are not there");
        const TileRun run{int(first), int(last), columns == 1};
        if (run.begin() >= run.end()) throw std::invalid_argument("a batch that ends before it begins");
        std::vector<uint16_t> w;
        for (uint32_t i = 0; i < words; i++) w.push_back(uint16_t(take(2)));
        f.batches.push_back({run, std::move(w)});
    }
    if (at != data.size()) throw std::invalid_argument("bytes behind the frame");
    return f;
}

Frame render_indexed_scene(const IndexedScene& scene, const World& world, IndexedStats* stats, World* after) {
    World w = world;
    w.before.clear();
    for (const IndexedPass& pass : scene.before) {
        Lists lists;
        std::vector<Record> pb = board_records(pass.frame, &lists);
        draw_into(pb, w, pass.target, nullptr, &lists);
    }
    Frame image = render_indexed(scene.frame, w, stats);
    if (after) *after = w;
    return image;
}

Frame render_indexed(const IndexedFrame& frame, const World& world, IndexedStats* stats, const std::vector<Record>* against) {
    IndexedStats local;
    IndexedStats& s = stats ? *stats : local;

    Lists lists;
    std::vector<Record> pb = board_records(frame, &lists, &s, against);
    Frame image = render(pb, world, &s.passes, &lists);

    s.shade_setups = s.passes.shade.hw_fetches;
    std::set<uint16_t> used;
    for (const auto& seen : s.passes.seen) {
        std::set<uint16_t> here;
        for (uint16_t n : seen)
            for (uint16_t v : frame.triangles[n].v) here.insert(v), used.insert(v);
        s.visible_vertices += here.size();
    }
    s.vertices_used = used.size();

    s.caches.clear();
    for (int line : {1, 4, 8})
        for (int sets : {16, 64, 256}) {
            TexCache cache(line, sets);
            for (uint16_t n : s.passes.shade.hw_log)
                for (uint16_t v : frame.triangles[n].v) cache.use(v);
            s.caches.push_back({line, sets, cache.fetched});
        }
    return image;
}

}  // namespace pvr
