#include "setup.hpp"

#include <stdexcept>

#include <algorithm>
#include <cmath>

namespace pvr {

namespace {

// Floor and ceiling of a / 16 for any sign.
int floor16(int a) { return a >> 4; }
int ceil16(int a) { return (a + 15) >> 4; }

uint32_t fixed16(double v) {
    // Rounded to the nearest 1/65536, low 32 bits.
    return uint32_t(int64_t(std::llround(v * 65536.0)));
}

SourceLog* source_log = nullptr;

std::array<uint32_t, GEOM_RECORD_FIELDS + SHADE_RECORD_FIELDS> words_of(const Record& r) {
    std::array<uint32_t, GEOM_RECORD_FIELDS + SHADE_RECORD_FIELDS> w;
    std::copy(r.geom.begin(), r.geom.end(), w.begin());
    std::copy(r.shade.begin(), r.shade.end(), w.begin() + GEOM_RECORD_FIELDS);
    return w;
}

}  // namespace

void log_sources(SourceLog* log) { source_log = log; }
void log_source(const Record& r, const Source& source) {
    if (source_log) source_log->by_record[words_of(r)] = source;
}

const Source* SourceLog::find(const Record& r) const {
    auto at = by_record.find(words_of(r));
    return at == by_record.end() ? nullptr : &at->second;
}

// Twice the area, in 1/256 pixel^2.
static int64_t area2(const FixedVertex& p, const FixedVertex& q, const FixedVertex& r) {
    return int64_t(q.x - p.x) * (r.y - p.y) - int64_t(r.x - p.x) * (q.y - p.y);
}
// The columns and the rows of the pixels whose centres can be inside: the first and the last of each.
static std::array<int, 4> centres(const FixedVertex& c0, const FixedVertex& c1, const FixedVertex& c2, const Material& material) {
    int xlo = std::min({c0.x, c1.x, c2.x}), xhi = std::max({c0.x, c1.x, c2.x});
    int ylo = std::min({c0.y, c1.y, c2.y}), yhi = std::max({c0.y, c1.y, c2.y});
    int xmin = std::max(ceil16(xlo - 8), 0), xmax = std::min(floor16(xhi - 8), material.clip_w - 1);
    int ymin = std::max(ceil16(ylo - 8), 0), ymax = std::min(floor16(yhi - 8), material.clip_h - 1);
    return {xmin, xmax, ymin, ymax};
}
bool has_pixels(const FixedVertex& c0, const FixedVertex& c1, const FixedVertex& c2, const Material& material) {
    const auto [xmin, xmax, ymin, ymax] = centres(c0, c1, c2, material);
    return area2(c0, c1, c2) != 0 && xmin <= xmax && ymin <= ymax;
}

std::optional<Record> setup(FixedVertex c0, FixedVertex c1, FixedVertex c2, bool translucent, const Material& material) {
    // Positive is the winding the edge
    // functions below are written for; the other one gets two vertices swapped.
    int64_t area = area2(c0, c1, c2);
    if (area == 0) return std::nullopt;
    if (area < 0) {
        std::swap(c1, c2);
        area = -area;
    }

    // A pixel's centre is at 16 * p + 8. The centres that can be inside lie
    // between the smallest and the largest vertex coordinate.
    const auto [xmin, xmax, ymin, ymax] = centres(c0, c1, c2, material);
    if (xmin > xmax || ymin > ymax) return std::nullopt;

    Record r;
    r.geom[0] = uint32_t(xmin) | uint32_t(xmax) << 16;
    r.geom[1] = uint32_t(ymin) | uint32_t(ymax) << 16 | uint32_t(translucent) << 31 | Record::depth_bits(material.depth_func) |
             uint32_t(!material.depth_write) << 29 | uint32_t(translucent && material.alpha_ref > 0) << 27;

    const FixedVertex c[3] = {c0, c1, c2};
    for (int i = 0; i < 3; i++) {
        FixedVertex p = c[i], q = c[(i + 1) % 3];
        int a = p.y - q.y, b = q.x - p.x;
        int64_t cc = int64_t(p.x) * q.y - int64_t(q.x) * p.y;
        bool left_or_top = a > 0 || (a == 0 && b > 0);
        int64_t e0 = int64_t(a) * 8 + int64_t(b) * 8 + cc - (left_or_top ? 0 : 1);
        r.geom[2 + 2 * i] = uint32_t(int32_t(e0));
        r.geom[3 + 2 * i] = (uint32_t(a) & 0xFFFF) | (uint32_t(b) & 0xFFFF) << 16;
    }

    // A plane through the three vertices' values, in 16.16: its steps for a
    // pixel, in floating point and then rounded; its value at the first
    // pixel of the bounding box, worked out from a vertex, with half a unit
    // added so that taking the bits from 16 up rounds to the nearest instead
    // of down; and from there back to pixel (0, 0) with the rounded steps, so
    // that the value inside the triangle is the one meant and the rounding
    // error is all in the start value.
    double dx1 = c[1].x - c[0].x, dx2 = c[2].x - c[0].x;
    double dy1 = c[1].y - c[0].y, dy2 = c[2].y - c[0].y;
    // `bias` is the half unit; a value whose fraction is used too (S, T, Q)
    // gets none. The steps for a pixel are handed back for whoever wants them.
    auto plane = [&](double v0, double v1, double v2, uint32_t* out, double bias = 0.5, double* steps = nullptr) {
        double d1 = v1 - v0, d2 = v2 - v0;
        double sx = (d1 * dy2 - d2 * dy1) / double(area), sy = (d2 * dx1 - d1 * dx2) / double(area);
        uint32_t step_x = fixed16(sx * SUB), step_y = fixed16(sy * SUB);
        if (steps) steps[0] = sx * SUB, steps[1] = sy * SUB;
        double first = v0 + sx * (xmin * SUB + 8 - c[0].x) + sy * (ymin * SUB + 8 - c[0].y) + bias;
        out[0] = fixed16(first) - step_x * uint32_t(xmin) - step_y * uint32_t(ymin);
        out[1] = step_x;
        out[2] = step_y;
    };
    auto z = [&](int i) { return biased(c[i].z, material.depth_bias); };
    plane(z(0), z(1), z(2), &r.geom[8]);

    uint32_t mode = uint32_t(material.fog) << 20 | uint32_t(material.dither) << 21;
    const bool persp = material.persp_color, persp_alpha = persp && (c[0].a & c[1].a & c[2].a) != 255;
    double q[3] = {};
    if (material.texture || material.second || persp) {
        // Q is 1 / w scaled so that it is 2^31 at the vertex nearest the eye;
        // S and T are u / w and v / w on the same scale, less the 4096 that
        // the division puts back. The planes are made in units of 65536, as
        // the others are, so that the words come out as these whole numbers.
        double nearest = std::max({c[0].iw, c[1].iw, c[2].iw});
        double q_step[2];
        for (int i = 0; i < 3; i++) q[i] = std::round(2147483648.0 * c[i].iw / nearest);
        plane(q[0] / 65536, q[1] / 65536, q[2] / 65536, &r.shade[15], 0, q_step);

        // One texture: its S and T planes to `st`, its modes to `modes`, where it is to `where`.
        auto texture = [&](const Material& look, const std::array<double, 3>& uw, const std::array<double, 3>& vw, uint32_t* st, uint32_t& modes, uint32_t& where) {
            double sv[3], tv[3], s_step[2], t_step[2];
            for (int i = 0; i < 3; i++) sv[i] = uw[size_t(i)] / c[i].iw * q[i] / 4096, tv[i] = vw[size_t(i)] / c[i].iw * q[i] / 4096;
            plane(sv[0] / 65536, sv[1] / 65536, sv[2] / 65536, st, 0, s_step);
            plane(tv[0] / 65536, tv[1] / 65536, tv[2] / 65536, st + 3, 0, t_step);

            // Where among the texture's MIP levels: the level that is right
            // at the triangle's middle, as a word for pixel.hpp's mip_lod (the
            // sibling's mip_base). Right is the log2 of the texels that a step
            // of one pixel crosses, across or down, whichever is more.
            double sm = (sv[0] + sv[1] + sv[2]) / 3, tm = (tv[0] + tv[1] + tv[2]) / 3, qm = (q[0] + q[1] + q[2]) / 3;
            double most = 0;
            for (int way = 0; way < 2; way++) {
                double ss = s_step[way] * 65536, ts = t_step[way] * 65536, qs = q_step[way] * 65536;
                most = std::max(most, std::hypot(ss - sm / qm * qs, ts - tm / qm * qs) * 4096 / qm);
            }
            auto same = [&](int i, int j) { return uw[size_t(i)] / c[i].iw == uw[size_t(j)] / c[j].iw && vw[size_t(i)] / c[i].iw == vw[size_t(j)] / c[j].iw; };
            int base = -32768;
            if (most > 0 && !(same(0, 1) && same(1, 2))) {
                double level = std::log2(most) + look.mip_bias + 0.5 - 0.086;
                base = int(std::clamp(std::round(16 * level - 32 * (31 - std::log2(qm))), -32768.0, 32767.0));
            }
            if (!look.mip) base = 16 * look.level;
            if (look.tex.base % 64) throw std::invalid_argument("a texture's address is a multiple of 64");
            modes = (uint32_t(base) & 0xFFFF) | 1u << 16 | uint32_t(look.filter) << 17 | uint32_t(look.mip) << 18 |
                    uint32_t(look.trilinear) << 19 | uint32_t(look.tex.levels) << 22 |
                    uint32_t(look.wrap_u) << 23 | uint32_t(look.wrap_v) << 25 | uint32_t(look.tex.format) << 27;
            where = (look.tex.base & 0xFFFFFF) | uint32_t(look.tex.nu) << 24 | uint32_t(look.tex.nv) << 28;
        };
        uint32_t modes = 0;
        if (material.texture) texture(material, {c[0].uw, c[1].uw, c[2].uw}, {c[0].vw, c[1].vw, c[2].vw}, &r.shade[9], modes, r.shade[19]);
        mode |= modes;
        if (material.second) {
            const Material& two = *material.second;
            std::array<double, 3> uw, vw;
            for (size_t i = 0; i < 3; i++) uw[i] = (two.pair ? c[i].uw2 : c[i].uw) * (1 << two.scale), vw[i] = (two.pair ? c[i].vw2 : c[i].vw) * (1 << two.scale);
            texture(two, uw, vw, &r.shade[21], r.shade[27], r.shade[28]);
            r.shade[29] = uint32_t(two.blend) | uint32_t(two.alpha) << 3 | 1u << 11 | Record::alpha_bits(two.no_tex_alpha, two.no_vtx_alpha) << 16;
        }
    }
    // The colours and the alpha, linear or times Q.
    auto channel = [&](int FixedVertex::*of, bool in_perspective, uint32_t* out) {
        double v[3];
        for (int i = 0; i < 3; i++) v[i] = in_perspective ? std::floor((c[i].*of * q[i] + 128) / 256) / 65536 : c[i].*of;
        plane(v[0], v[1], v[2], out, in_perspective ? 0 : 0.5);
    };
    channel(&FixedVertex::r, persp, &r.shade[0]), channel(&FixedVertex::g, persp, &r.shade[3]), channel(&FixedVertex::b, persp, &r.shade[6]);
    channel(&FixedVertex::a, persp_alpha, &r.shade[30]);
    r.shade[29] |= Record::combine_bits(material.combine, material.color_last) | Record::persp_bits(persp, persp_alpha);
    r.shade[18] = mode;
    if (translucent) r.shade[20] = Record::blend_bits(material.blend) | uint32_t(material.alpha) << 8 | uint32_t(material.alpha_ref) << 16 |
                                 Record::alpha_bits(material.no_tex_alpha, material.no_vtx_alpha) << 6 |
                                 Record::end_bits(material.depth_func, !material.depth_write);
    return r;
}

int submit(std::vector<Record>& out, Vertex p0, Vertex p1, Vertex p2, uint16_t colour, bool translucent) {
    double r = (colour >> 11) * 255.0 / 31, g = ((colour >> 5) & 63) * 255.0 / 63, b = (colour & 31) * 255.0 / 31;
    for (Vertex* p : {&p0, &p1, &p2}) p->r = r, p->g = g, p->b = b;
    return submit(out, p0, p1, p2, translucent, Material{});
}

Texture add_texture(World& world, int nu, int nv, bool levels, uint16_t (*colour)(int u, int v), int format) {
    std::vector<uint16_t> texels;
    for (int v = 0; v < 1 << nv; v++)
        for (int u = 0; u < 1 << nu; u++) texels.push_back(colour(u, v));
    return add_texture(world, nu, nv, levels, texels, format);
}
Texture add_texture(World& world, int nu, int nv, bool levels, std::span<const uint16_t> texels, int format) {
    Texture tex{uint32_t((world.mem.size() + 63) / 64 * 64), nu, nv, levels};
    tex.format = format;
    world.mem.resize(tex.base + texture_words(nu, nv, levels));
    int w = 1 << nu, h = 1 << nv;
    struct F {
        double r, g, b, a;
    };
    // Red, green, blue, alpha: how many bits, and where the lowest is.
    static const int BITS[3][4] = {{5, 6, 5, 0}, {5, 5, 5, 1}, {4, 4, 4, 4}}, LOW[3][4] = {{11, 5, 0, 16}, {10, 5, 0, 15}, {8, 4, 0, 12}};
    const int *bits = BITS[format], *low = LOW[format];
    auto part = [&](uint16_t c, int k) { return bits[k] ? ((c >> low[k]) & ((1 << bits[k]) - 1)) / double((1 << bits[k]) - 1) : 1.0; };
    auto word = [&](double v, int k) { return bits[k] ? std::lround(v * ((1 << bits[k]) - 1)) << low[k] : 0L; };
    std::vector<F> level(size_t(w * h));
    for (int v = 0; v < h; v++)
        for (int u = 0; u < w; u++) {
            uint16_t c = texels[size_t(v * w + u)];
            level[size_t(v * w + u)] = {part(c, 0), part(c, 1), part(c, 2), part(c, 3)};
        }
    for (int n = 0;; n++) {
        for (int v = 0; v < h; v++)
            for (int u = 0; u < w; u++) {
                F f = level[size_t(v * w + u)];
                world.mem[tex.base + texel_offset(nu, nv, n, uint32_t(u), uint32_t(v))] =
                    uint16_t(word(f.r, 0) | word(f.g, 1) | word(f.b, 2) | word(f.a, 3));
            }
        if (!levels || (w == 1 && h == 1)) break;
        int hw = std::max(w / 2, 1), hh = std::max(h / 2, 1), ax = w / hw, ay = h / hh;
        std::vector<F> half(size_t(hw * hh));
        for (int v = 0; v < hh; v++)
            for (int u = 0; u < hw; u++) {
                // A colour counts as much as its texel is there: none of a transparent one's, unless all four are.
                F sum{0, 0, 0, 0}, plain = sum;
                for (int dy = 0; dy < ay; dy++)
                    for (int dx = 0; dx < ax; dx++) {
                        F f = level[size_t((ay * v + dy) * w + ax * u + dx)];
                        sum.r += f.r * f.a, sum.g += f.g * f.a, sum.b += f.b * f.a, sum.a += f.a;
                        plain.r += f.r, plain.g += f.g, plain.b += f.b;
                    }
                half[size_t(v * hw + u)] = sum.a > 0 ? F{sum.r / sum.a, sum.g / sum.a, sum.b / sum.a, sum.a / (ax * ay)}
                                                   : F{plain.r / (ax * ay), plain.g / (ax * ay), plain.b / (ax * ay), 0};
            }
        level.swap(half);
        w = hw, h = hh;
    }
    return tex;
}

static FixedVertex snap(const Vertex& p) {
    return FixedVertex{std::clamp(int(std::lround(p.x * SUB)), 0, COORD_MAX),
                       std::clamp(int(std::lround(p.y * SUB)), 0, COORD_MAX),
                       std::clamp(int(std::lround(1 + p.z * 65533.0)), 1, 65534),
                       std::clamp(int(std::lround(p.r)), 0, 255), std::clamp(int(std::lround(p.g)), 0, 255),
                       std::clamp(int(std::lround(p.b)), 0, 255), p.u, p.v, p.w, p.u2, p.v2, std::clamp(int(std::lround(p.a)), 0, 255)};
}
std::vector<FixedVertex> to_screen(Vertex p0, Vertex p1, Vertex p2, const Material& material) {
    // Clipped against the four sides of the screen, one after the other
    // (Sutherland-Hodgman). Depth and colour are linear on the screen, so
    // they are interpolated along; of the texture it is u / w, v / w and 1 / w that
    // are, so those stand in u, v and w while the clipping goes on. Colours in perspective as well: times 1 / w here, and back at the end.
    for (Vertex* p : {&p0, &p1, &p2}) p->u /= p->w, p->v /= p->w, p->u2 /= p->w, p->v2 /= p->w, p->w = 1 / p->w;
    auto colours_times = [](Vertex& p, double by) { p.r *= by, p.g *= by, p.b *= by, p.a *= by; };
    if (material.persp_color)
        for (Vertex* p : {&p0, &p1, &p2}) colours_times(*p, p->w);
    std::vector<Vertex> poly = {p0, p1, p2}, next;
    auto clip = [&](auto inside, auto cross) {
        next.clear();
        for (size_t i = 0; i < poly.size(); i++) {
            Vertex a = poly[i], b = poly[(i + 1) % poly.size()];
            bool ia = inside(a), ib = inside(b);
            if (ia) next.push_back(a);
            if (ia != ib) next.push_back(cross(a, b));
        }
        poly.swap(next);
    };
    auto at_x = [](double x) {
        return [x](Vertex a, Vertex b) {
            double t = (x - a.x) / (b.x - a.x);
            return Vertex{x, a.y + t * (b.y - a.y), a.z + t * (b.z - a.z), a.r + t * (b.r - a.r), a.g + t * (b.g - a.g), a.b + t * (b.b - a.b),
                         a.u + t * (b.u - a.u), a.v + t * (b.v - a.v), a.w + t * (b.w - a.w), a.u2 + t * (b.u2 - a.u2), a.v2 + t * (b.v2 - a.v2), a.a + t * (b.a - a.a)};
        };
    };
    auto at_y = [](double y) {
        return [y](Vertex a, Vertex b) {
            double t = (y - a.y) / (b.y - a.y);
            return Vertex{a.x + t * (b.x - a.x), y, a.z + t * (b.z - a.z), a.r + t * (b.r - a.r), a.g + t * (b.g - a.g), a.b + t * (b.b - a.b),
                         a.u + t * (b.u - a.u), a.v + t * (b.v - a.v), a.w + t * (b.w - a.w), a.u2 + t * (b.u2 - a.u2), a.v2 + t * (b.v2 - a.v2), a.a + t * (b.a - a.a)};
        };
    };
    clip([](Vertex p) { return p.x >= 0; }, at_x(0));
    const double cw = material.clip_w, ch = material.clip_h;
    clip([cw](Vertex p) { return p.x <= cw; }, at_x(cw));
    clip([](Vertex p) { return p.y >= 0; }, at_y(0));
    clip([ch](Vertex p) { return p.y <= ch; }, at_y(ch));
    if (poly.size() < 3) return {};
    if (material.persp_color)
        for (Vertex& p : poly) colours_times(p, 1 / p.w);

    std::vector<FixedVertex> fixed;
    for (const Vertex& p : poly) fixed.push_back(snap(p));
    return fixed;
}

int submit(std::vector<Record>& out, Vertex p0, Vertex p1, Vertex p2, bool translucent, const Material& material) {
    const std::vector<FixedVertex> poly = to_screen(p0, p1, p2, material);
    int made = 0;
    for (size_t i = 1; i + 1 < poly.size(); i++) {
        if (out.size() >= size_t(MAX_TRIANGLES)) break;
        if (auto r = setup(poly[0], poly[i], poly[i + 1], translucent, material)) {
            log_source(*r, Source{{poly[0], poly[i], poly[i + 1]}, material, translucent});
            out.push_back(*r);
            made++;
        }
    }
    return made;
}

}  // namespace pvr
