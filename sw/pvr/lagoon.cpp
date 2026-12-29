// The scene `lagoon`: a jungle island with a ruined temple, to be looked at and to be measured. Ten seconds in a closed loop, the
// seed is the frame in 60ths of a second. It has what the renderer can do to a pixel, each for what it is there for:
//
//   two textures   grass and sand mixed by the vertex alpha and lit by the vertex colour last (the ground); a light map by the second
//                  pair of coordinates, modulate 2x (the temple's floor and wall); an environment map, added (the gold ring);
//                  a detail texture, added signed (stone, cloth); a second layer of ripples, added (the water)
//   vertex alpha   the water towards the shore, and by the angle it is seen at; shafts of light, smoke, glows, shadows
//   perspective    vertex colour and vertex alpha, everywhere
//   combine modes  all six: modulate, modulate 2x, add (sky, crystals), add signed (trunks), decal (banners), the texture alone (glows)
//   blending       replace with an alpha test (leaves), add, by the alpha, modulate (shadows)
//   and            fog, depth bias, MIP levels, wrap modes. What the water mirrors is drawn below it once more.
//
// It is a program on the graphics API (gpu.hpp): textures, fog and pipelines once (`LagoonShow`, `Looks`), then for each frame three command
// lists of indexed batches: what is opaque, the leaves, what is blended. The model draws the same frames (`scene_lagoon`).
//
// The seed's thousands leave something out, to see what it costs: 1 the second textures, 2 what is translucent and not a leaf, 3 perspective of
// colour and alpha, 4 the fog, 5 trilinear filtering (bilinear then), 6 what the water mirrors, 7 the leaves.
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <initializer_list>
#include <memory>
#include <span>
#include <vector>

#include "gpu.hpp"
#include "lagoon.hpp"
#include "scenes.hpp"
#include "setup.hpp"

namespace pvr {

std::vector<Record> scene_lagoon(unsigned seed, World& world);

namespace {

constexpr double PI = 3.14159265358979, TAU = 2 * PI, SECONDS = 10;
constexpr double NEAR = 0.25, FAR = 220, FOCAL = 430;

// ---- vectors ---------------------------------------------------------------------
struct P3 {
    double x = 0, y = 0, z = 0;
    P3 operator+(P3 b) const { return {x + b.x, y + b.y, z + b.z}; }
    P3 operator-(P3 b) const { return {x - b.x, y - b.y, z - b.z}; }
    P3 operator*(double k) const { return {x * k, y * k, z * k}; }
};
double dot(P3 a, P3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
P3 cross(P3 a, P3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
double length(P3 a) { return std::sqrt(dot(a, a)); }
P3 unit(P3 a) { return a * (1 / std::max(length(a), 1e-9)); }
P3 mix(P3 a, P3 b, double t) { return a + (b - a) * t; }
double mix(double a, double b, double t) { return a + (b - a) * t; }
double smooth(double a, double b, double x) {
    double t = std::clamp((x - a) / (b - a), 0.0, 1.0);
    return t * t * (3 - 2 * t);
}

// ---- noise -----------------------------------------------------------------------
double hash(int x, int y, int k) {
    uint32_t h = uint32_t(x) * 374761393u + uint32_t(y) * 668265263u + uint32_t(k) * 2147483647u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return ((h ^ (h >> 16)) & 0xFFFF) / 65535.0;
}
// Smooth, 0 to 1, again the same after `period` cells.
double noise(double x, double y, int period, int k) {
    int i = int(std::floor(x)), j = int(std::floor(y));
    double fx = smooth(0, 1, x - i), fy = smooth(0, 1, y - j);
    auto at = [&](int a, int b) { return hash(((a % period) + period) % period, ((b % period) + period) % period, k); };
    return mix(mix(at(i, j), at(i + 1, j), fx), mix(at(i, j + 1), at(i + 1, j + 1), fx), fy);
}
// Of a texture's texel, `size` texels a side: four of them, each twice as fine as the one before.
double cloudy(int u, int v, int size, int cells, int k) {
    double sum = 0, weight = 0.5;
    for (int o = 0; o < 4; o++, cells *= 2, weight /= 2) sum += weight * noise(double(u) * cells / size, double(v) * cells / size, cells, k + o);
    return sum / 0.9375;
}
uint16_t rgb(double r, double g, double b) {
    auto c = [](double x) { return int(std::clamp(x, 0.0, 255.0)); };
    return rgb565(c(r), c(g), c(b));
}
uint16_t rgb(P3 c) { return rgb(c.x, c.y, c.z); }
uint16_t argb4(double a, double r, double g, double b) {
    auto c = [](double x) { return uint32_t(std::clamp(x / 17 + 0.5, 0.0, 15.0)); };
    return uint16_t(c(a) << 12 | c(r) << 8 | c(g) << 4 | c(b));
}

// ---- the place --------------------------------------------------------------------
// Metres; the water is at y = 0. The temple's long side goes along z.
const P3 SUN = unit({-0.72, 0.46, 0.62});
constexpr double FLOOR = 2.0, HALF_X = 4, HALF_Z = 6;        // the platform
struct Column {
    double x, z, top;
};
constexpr double THICK = 0.36;
const Column COLUMNS[8] = {{-3, -4.5, 6}, {-3, -1.5, 6}, {-3, 1.5, 6}, {-3, 4.5, 6}, {3, -4.5, 6}, {3, -1.5, 3.7}, {3, 1.5, 6}, {3, 4.5, 6}};
struct Box {
    P3 low, high;
};
const Box BEAMS[3] = {{{-3.45, 6, -5}, {-2.55, 6.6, 5}}, {{2.55, 6, 1}, {3.45, 6.6, 5}}, {{-2.55, 6, -4.9}, {3.4, 6.55, -4.1}}};
const Box WALL = {{-3.15, FLOOR, -4.2}, {-2.85, 5.2, -1.8}};
const P3 FIRES[2] = {{-2.5, 4.3, -7.0}, {3.1, 4.3, -7.0}};
const P3 RING{0, 3.75, 0.3};

double shore_at(double a) { return 12.8 + 1.3 * std::sin(2 * a + 0.7) + 0.8 * std::sin(5 * a + 2); }     // how far out the water begins
double ground(double x, double z) {
    const double r = std::hypot(x, z), a = std::atan2(z, x);
    if (r < 30) {
        const double shore = shore_at(a);
        double h = 1.75 * (1 - smooth(shore - 5.2, shore + 0.2, r)) + 0.12;
        h -= 0.16 * std::max(0.0, r - shore + 0.6);
        return h + (r > 7.6 ? 0.16 * std::sin(1.7 * x + 0.4) * std::sin(1.3 * z + 1) * smooth(7.6, 9, r) * (1 - smooth(11, 13, r)) : 0);
    }
    const double tall = 15 + 6 * std::sin(3 * a + 1) + 4 * std::sin(7 * a) + 2 * std::sin(13 * a + 2);
    return -1 + 1.6 * smooth(36, 42, r) + tall * smooth(41, 62, r);
}
P3 ground_normal(double x, double z) {
    const double d = 0.2;
    return unit({ground(x - d, z) - ground(x + d, z), 2 * d, ground(x, z - d) - ground(x, z + d)});
}

// Is there something of the temple between a place and the sun?
bool ray_hits(P3 p, P3 d, const Box& b) {
    double in = 1e-3, out = 1e9;
    for (auto [o, v, lo, hi] : {std::array{p.x, d.x, b.low.x, b.high.x}, std::array{p.y, d.y, b.low.y, b.high.y}, std::array{p.z, d.z, b.low.z, b.high.z}}) {
        double t0 = (lo - o) / v, t1 = (hi - o) / v;
        in = std::max(in, std::min(t0, t1)), out = std::min(out, std::max(t0, t1));
    }
    return in < out;
}
bool in_shadow(P3 p, P3 d) {
    for (const Column& c : COLUMNS) {
        double dx = p.x - c.x, dz = p.z - c.z, a = d.x * d.x + d.z * d.z, b = dx * d.x + dz * d.z, k = dx * dx + dz * dz - THICK * THICK, root = b * b - a * k;
        if (root <= 0 || k < 0) continue;
        double t = (-b - std::sqrt(root)) / a;
        if (t > 1e-3 && p.y + t * d.y < c.top) return true;
    }
    for (const Box& b : BEAMS)
        if (ray_hits(p, d, b)) return true;
    return ray_hits(p, d, WALL);
}
double sunlight(P3 p) {              // 0 to 1, soft at the edges
    int lit = 0;
    for (int i = 0; i < 9; i++) lit += !in_shadow(p, unit(SUN + P3{0.022 * (i % 3 - 1), 0.022 * (i / 3 - 1), 0}));
    return lit / 9.0;
}

// Light as a vertex colour or a light map's texel has it: 128 changes nothing (modulate 2x).
P3 light(P3 p, P3 n, double sun, const double* fires) {
    P3 c = P3{70, 88, 98} * (0.66 + 0.34 * n.y) + P3{150, 122, 74} * (sun * std::max(0.0, dot(n, SUN)));
    for (int i = 0; i < 2; i++) {
        P3 to = FIRES[i] - p;
        double d = length(to);
        c = c + P3{150, 78, 26} * (fires[i] * (0.25 + 0.75 * std::max(0.0, dot(n, to) / d)) * 3.2 / (1.2 + d * d));
    }
    return c;
}

// ---- textures ---------------------------------------------------------------------
// As if painted by hand: strong colours, few shades, light on the upper edges of things.
double strokes(int u, int v, int size, int cells, int k) {      // dabs of a brush: patches of one shade each
    const double x = double(u) * cells / size, y = double(v) * cells / size;
    double best = 9, shade = 0;
    for (int j = int(y) - 1; j <= int(y) + 1; j++)
        for (int i = int(x) - 1; i <= int(x) + 1; i++) {
            const int a = ((i % cells) + cells) % cells, b = ((j % cells) + cells) % cells;
            const double dx = i + hash(a, b, k) - x, dy = (j + hash(a, b, k + 1) - y) * 0.7, d = dx * dx + dy * dy;
            if (d < best) best = d, shade = hash(a, b, k + 2);
        }
    return std::clamp(shade * 0.75 + 0.25 - 0.35 * best, 0.0, 1.0);
}
P3 painted(double t, P3 dark, P3 middle, P3 bright) { return t < 0.5 ? mix(dark, middle, 2 * t) : mix(middle, bright, 2 * t - 1); }
// Stone with a bevel, cracks and moss that runs down it. `edge`: how far in from the stone's edge; `up`: nearer the upper than the lower one.
uint16_t old_stone(int u, int v, double edge, bool up, double shade, int k) {
    double t = 0.28 + 0.34 * shade + 0.3 * strokes(u, v, 128, 12, k) + 0.14 * (cloudy(u, v, 128, 8, k + 5) - 0.5);
    if (edge < 1.5) t = 0.02;
    else if (edge < 4) t += up ? 0.3 : -0.16;
    if (std::fabs(cloudy(u, v, 128, 5, k + 9) - 0.5) < 0.012) t -= 0.26;
    P3 c = painted(std::clamp(t, 0.0, 1.0), {42, 50, 52}, {116, 124, 108}, {196, 196, 160});
    const double moss = smooth(0.5, 0.62, cloudy(u, v, 128, 4, k + 13) + (up && edge < 9 ? 0.1 : 0));
    return rgb(mix(c, painted(std::clamp(t + 0.1, 0.0, 1.0), {26, 46, 22}, {70, 104, 38}, {130, 156, 62}), 0.85 * moss));
}

constexpr int LM = 128;                       // the light maps' texture: 8 texels a metre, three parts
struct Part {
    int x, y;
    P3 at, along, down;
    double w, h;
};
const Part PARTS[3] = {{0, 0, {-HALF_X, FLOOR, -HALF_Z}, {1, 0, 0}, {0, 0, 1}, 2 * HALF_X, 2 * HALF_Z},
                       {68, 0, {WALL.high.x, WALL.high.y, WALL.low.z}, {0, 0, 1}, {0, -1, 0}, WALL.high.z - WALL.low.z, WALL.high.y - WALL.low.y},
                       {68, 32, {WALL.low.x, WALL.high.y, WALL.low.z}, {0, 0, 1}, {0, -1, 0}, WALL.high.z - WALL.low.z, WALL.high.y - WALL.low.y}};
uint16_t light_texel(int u, int v) {
    static const std::vector<uint16_t> map = [] {
        std::vector<uint16_t> m(LM * LM, rgb565(70, 86, 94));
        const double fires[2] = {1, 1};
        for (int k = 0; k < 3; k++) {
            const Part& q = PARTS[k];
            const P3 n = k == 0 ? P3{0, 1, 0} : k == 1 ? P3{1, 0, 0} : P3{-1, 0, 0};
            for (int j = 0; j <= int(q.h * 8) + 1; j++)
                for (int i = 0; i <= int(q.w * 8) + 1; i++) {
                    P3 p = q.at + q.along * (i / 8.0) + q.down * (j / 8.0) + n * 0.02;
                    double dark = 1;          // beside what stands there
                    if (k == 0)
                        for (const Column& c : COLUMNS) dark = std::min(dark, 0.45 + 0.55 * smooth(THICK, THICK + 0.7, std::hypot(p.x - c.x, p.z - c.z)));
                    if (k == 0) dark = std::min(dark, 0.45 + 0.55 * smooth(0.5, 1.2, std::hypot(p.x - RING.x, p.z - RING.z)));
                    P3 c = light(p, n, sunlight(p), fires) * dark;
                    m[size_t((q.y + j) * LM + q.x + i)] = rgb(c.x, c.y, c.z);
                }
        }
        return m;
    }();
    return map[size_t(v * LM + u)];
}

struct Textures {
    Texture grass, sand, rock, slabs, blocks, marble, light, detail, gold, mirror, water, ripples, sky, bark, frond, fern, flame, smoke, glow, shadow, emblem, runes, weave, totem, thatch, planks, vine, tree;
};
using Texel = uint16_t (*)(int u, int v);
Texture add_texture(gpu::Device& gpu, int nu, int nv, bool levels, Texel colour, int format = TEX_565) {
    std::vector<uint16_t> texels;
    for (int v = 0; v < 1 << nv; v++)
        for (int u = 0; u < 1 << nu; u++) texels.push_back(colour(u, v));
    return gpu.create_texture(nu, nv, levels, texels, format);
}
Textures make_textures(gpu::Device& w) {
    Textures t;
    t.grass = add_texture(w, 7, 7, true, [](int u, int v) {
        double blade = strokes(u * 2, v, 128, 20, 1), t = 0.62 * blade + 0.38 * cloudy(u, v, 128, 5, 4);
        return rgb(painted(t, {28, 70, 26}, {78, 126, 38}, {150, 176, 68}));
    });
    t.sand = add_texture(w, 7, 7, true, [](int u, int v) {
        double wave = 0.5 + 0.5 * std::sin(TAU * (v / 16.0 + 0.7 * noise(u / 16.0, v / 16.0, 8, 13))), t = 0.4 * strokes(u, v, 128, 9, 11) + 0.35 * wave + 0.25 * cloudy(u, v, 128, 4, 14);
        return rgb(painted(t, {160, 122, 74}, {202, 166, 108}, {232, 204, 150}));
    });
    t.rock = add_texture(w, 7, 7, true, [](int u, int v) {        // the hills from afar: one crown of leaves beside the other
        double best = 9, shade = 0, x = u / 128.0 * 9, y = v / 128.0 * 9;
        for (int j = int(y) - 1; j <= int(y) + 1; j++)
            for (int i = int(x) - 1; i <= int(x) + 1; i++) {
                const int a = (i + 9) % 9, b = (j + 9) % 9;
                const double dx = i + 0.2 + 0.6 * hash(a, b, 21) - x, dy = j + 0.2 + 0.6 * hash(a, b, 22) - y, d = std::hypot(dx, dy) / (0.6 + 0.3 * hash(a, b, 23));
                if (d < best) best = d, shade = 0.95 - 0.95 * d + 0.35 * dy + 0.3 * (hash(a, b, 24) - 0.5);
            }
        return rgb(painted(std::clamp(shade * 0.75 + 0.4 * (strokes(u, v, 128, 30, 25) - 0.4), 0.0, 1.0), {10, 40, 26}, {48, 104, 34}, {150, 184, 62}));
    });
    t.slabs = add_texture(w, 7, 7, true, [](int u, int v) {
        int row = v / 32, x = (u + (row & 1) * 32) & 127, e = std::min({x & 63, 63 - (x & 63), v & 31, 31 - (v & 31)});
        return old_stone(u, v, e, std::min(x & 63, v & 31) == e, hash(x / 64, row, 31), 32);
    });
    t.blocks = add_texture(w, 7, 7, true, [](int u, int v) {      // the lower course with a band of steps cut into it
        int row = v / 32, x = (u + (row & 1) * 24) & 127, e = std::min({x & 63, 63 - (x & 63), v & 31, 31 - (v & 31)});
        double edge = e;
        if (row & 1) {
            const int a = x % 32, b = 24 - (v & 31), step = a < 16 ? a / 4 : 7 - a / 4;
            if (b > 2 && b < 18) edge = std::min(edge, std::fabs(b - 3.5 - 4.0 * step) + 0.6);
        }
        return old_stone(u, v, edge, (v & 31) < 16, hash(x / 64, row, 41), 42);
    });
    t.marble = add_texture(w, 6, 7, true, [](int u, int v) {      // a column's drums, a carved band on every second
        const int y = v % 64, e = std::min(y, 63 - y);
        double edge = e;
        if (y > 22 && y < 42) {
            const double a = u % 32 - 15.5, b = y - 32;
            edge = std::min({edge, std::fabs(std::hypot(a, b) - 7) + 0.7, std::fabs(std::fabs(b) - 9.5) + 0.7, std::max(1.0, std::hypot(a, b) - 1)});
        }
        return old_stone(u * 2 & 127, v, edge, y < 30, hash(0, v / 64, 51), 52);
    });
    t.light = add_texture(w, 7, 7, false, light_texel);
    t.detail = add_texture(w, 6, 6, true, [](int u, int v) {
        double k = 128 + 48 * (cloudy(u, v, 64, 8, 61) - 0.5) + 14 * (hash(u, v, 62) - 0.5);
        return rgb(k, k, k);
    });
    t.gold = add_texture(w, 6, 6, true, [](int u, int v) {
        const int a = u % 32 - 16, b = v % 32 - 16;
        double t = 0.35 + 0.35 * strokes(u, v, 64, 8, 71), d = std::fabs(std::abs(a) + std::abs(b) - 10.0);
        if (d < 1.6) t = 0.05;
        else if (d < 3) t += 0.3;
        return rgb(painted(std::clamp(t, 0.0, 1.0), {92, 48, 12}, {206, 138, 34}, {255, 222, 110}));
    });
    t.mirror = add_texture(w, 6, 6, true, [](int u, int v) {      // the surroundings on a ball: sky, a bright rim of the horizon, ground
        double y = 1 - v / 31.5, x = u / 31.5 - 1, n = 0.12 * noise(u / 8.0, 0, 8, 81), sun = std::exp(-((x + 0.45) * (x + 0.45) + (y - 0.35) * (y - 0.35)) * 26);
        double band = std::exp(-(y - n) * (y - n) * 34);
        return rgb(16 + 120 * band + 235 * sun, 14 + 84 * band + 205 * sun + 20 * std::max(0.0, y), 4 + 30 * band + 130 * sun + 36 * std::max(0.0, y));
    });
    t.water = add_texture(w, 7, 7, true, [](int u, int v) {
        double k = std::pow(1 - std::fabs(2 * cloudy(u, v, 128, 6, 95) - 1), 5), t = 0.55 * strokes(u, v, 128, 9, 91) + 0.5 * k;
        return rgb(painted(std::clamp(t, 0.0, 1.0), {4, 84, 118}, {14, 142, 156}, {120, 224, 206}));
    });
    t.ripples = add_texture(w, 7, 7, true, [](int u, int v) {
        double k = std::pow(1 - std::fabs(2 * cloudy(u, v, 128, 5, 101) - 1), 13);
        return rgb(150 * k, 190 * k, 170 * k);
    });
    t.sky = add_texture(w, 8, 7, true, [](int u, int v) {        // clouds: to be added to the sky's colour; nothing at the top
        double n = 0, k = 0.5;
        for (int o = 0; o < 4; o++, k /= 2) n += k * noise(u * (4 << o) / 256.0, v * (10 << o) / 128.0, 4 << o, 111 + o);
        double c = smooth(0.47, 0.66, n) * (0.62 + 0.5 * smooth(0.5, 0.75, n)) * smooth(0, 30, v) * (1 - 0.6 * smooth(100, 127, v));
        return rgb(136 * c, 104 * c, 72 * c);
    });
    t.bark = add_texture(w, 5, 6, true, [](int u, int v) {        // rings with ragged edges
        const int y = (v + int(2.5 * std::sin(TAU * u / 16.0))) & 15;
        double t = 0.3 + 0.35 * strokes(u, v, 64, 10, 121) + (y < 2 ? -0.35 : y < 5 ? 0.3 : 0);
        return rgb(painted(std::clamp(t, 0.0, 1.0), {52, 34, 24}, {136, 100, 62}, {206, 170, 112}));
    });
    t.frond = add_texture(w, 7, 6, true, [](int u, int v) {       // from the stem, u = 0, to the tip
        double x = u / 127.0, y = std::fabs(v - 31.5) / 31.5, wide = std::pow(std::sin(PI * std::min(1.0, 0.1 + 0.9 * x)), 0.5);
        double comb = std::fmod(u + 30 * y, 12.0) / 12;
        bool leaf = y < 0.07 || (y < wide && comb < 0.86 - 0.34 * y);
        double t = y < 0.05 ? 0.95 : 0.2 + 0.75 * comb * (1 - 0.4 * y) + 0.2 * y;
        P3 c = painted(std::clamp(t, 0.0, 1.0), {16, 66, 26}, {70, 138, 34}, {190, 214, 78});
        return argb4(leaf ? 255 : 0, c.x, c.y, c.z);
    }, TEX_4444);
    t.fern = add_texture(w, 6, 6, true, [](int u, int v) {
        double best = 9, y = (63 - v) / 63.0, k = 0;
        for (int i = 0; i < 9; i++) {                             // blades from the middle below, bent outwards
            double lean = (i - 4) * 0.2, x = 31.5 + 34 * lean * std::pow(y, 1.5) * 1.3 + (i - 4) * 1.6, tall = 0.96 - 0.09 * std::abs(i - 4) * (0.8 + 0.4 * hash(i, 0, 141));
            double d = std::fabs(u - x) - 3.4 * std::max(0.0, 1 - y / tall);
            if (y < tall && d < best) best = d, k = 0.6 + 0.5 * y + 0.12 * (i % 3);
        }
        P3 c = painted(std::clamp(1.5 * (std::max(k, 0.62) - 0.6) - 0.1 * best * (best < 0), 0.0, 1.0), {18, 76, 30}, {74, 150, 38}, {196, 222, 84});
        return argb4(best < 0 ? 255 : 0, c.x, c.y, c.z);
    }, TEX_4444);
    t.flame = add_texture(w, 6, 6, true, [](int u, int v) {
        double y = (63 - v) / 63.0, x = (u - 31.5) / 31.5 + 0.22 * (noise(y * 5, 3, 64, 151) - 0.5) * y * 2;
        double body = std::max(0.0, 1 - std::fabs(x) / (0.62 * std::pow(std::max(0.0, 1 - y), 0.75) * smooth(-0.1, 0.22, y) + 0.02)) * smooth(0, 0.08, y);
        return rgb(330 * body, 250 * body * body, 150 * std::pow(body, 4));
    });
    t.smoke = add_texture(w, 6, 6, true, [](int u, int v) {
        double r = std::hypot(u - 31.5, v - 31.5) / 31.5, n = cloudy(u, v, 64, 4, 161);
        return argb4(255 * (1 - smooth(0.25, 0.98, r + 0.5 * (n - 0.5))) * (0.55 + 0.45 * n), 120 + 90 * n, 112 + 84 * n, 116 + 84 * n);
    }, TEX_4444);
    t.glow = add_texture(w, 5, 5, true, [](int u, int v) {
        double k = std::max(0.0, 1 - std::hypot(u - 15.5, v - 15.5) / 15.5);
        return rgb(255 * k * k, 176 * k * k, 100 * k * k * k);
    });
    t.shadow = add_texture(w, 5, 5, true, [](int u, int v) {
        double k = 255 - 150 * (1 - smooth(0.2, 0.95, std::hypot(u - 15.5, v - 15.5) / 15.5));
        return rgb(k, k, k + 6);
    });
    t.emblem = add_texture(w, 6, 6, true, [](int u, int v) {      // a mask with tusks and feathers, in bone white; holes show the cloth
        const double x = std::fabs(u - 31.5), y = v - 34.0;
        double face = std::min(13.5 - 0.32 * std::fabs(y + 2) - x, 19 - std::fabs(y));                                  // a long face
        face = std::min({face, std::hypot((x - 6.5) * 0.8, (y + 4 - 0.35 * x) * 1.6) - 3.6, std::hypot(x * 1.2, y - 5) - 2.2});   // eyes and nose
        if (y > 9 && y < 14) face = std::min(face, std::fabs(std::fmod(x + 1.5, 4.0) - 2) * 1.4 - 0.5);                // teeth
        const double tusk = 2.4 - 0.08 * (14 - y) - std::fabs(x - 14 - 0.022 * (y - 12) * (y - 12) * (y < 12 ? 1 : 0));
        double in = std::max(face, y < 13 && y > -8 ? tusk : -9.0);
        for (int i = 0; i < 4; i++) in = std::max(in, std::min(2.6 - std::fabs(x - i * (5.5 + 0.28 * (-18 - y))), std::min(-19 - y, y + 33 - 2 * i)));
        const bool red = y < -19 || (std::fabs(y - 1) < 1.6 && x > 7);
        return argb4(std::clamp(in * 130 + 110, 0.0, 255.0), red ? 226 : 244, red ? 84 : 232, red ? 40 : 190);
    }, TEX_4444);
    t.runes = add_texture(w, 7, 5, true, [](int u, int v) {       // eight signs in a row
        int k = u / 16, x = u % 16 - 8, y = v - 16;
        double d = std::min(std::fabs(double(x)), std::fabs(std::abs(x) + std::abs(y - (k % 3 - 1) * 4) - 5.0 - k % 2));
        if (k % 4 == 1) d = std::min(d, std::fabs(double(x) - y / 2.0));
        if (k % 4 == 2) d = std::min(d, std::fabs(std::hypot(x, y) - 6));
        double c = std::abs(y) > 11 ? 0 : std::clamp(1.9 - d, 0.0, 1.0);
        return rgb(110 * c, 255 * c, 96 * c);
    });
    t.weave = add_texture(w, 4, 4, true, [](int u, int v) {
        double k = 128 + ((u / 2 + v / 2) & 1 ? 12 : -12) + 12 * (hash(u, v, 171) - 0.5);
        return rgb(k, k, k);
    });
    t.totem = add_texture(w, 6, 7, true, [](int u, int v) {       // two faces of painted wood, one on the other
        const int k = v / 64, y = v % 64;
        const double x = std::fabs(u - 31.5), grain = 0.36 + 0.3 * strokes(u, v / 3, 64, 12, 181);
        P3 c = painted(grain, {54, 28, 16}, {138, 84, 42}, {206, 150, 84});
        const P3 paint = k ? P3{214, 66, 30} : P3{32, 158, 150};
        const double eye = std::hypot((x - 15) * 0.8, y - 21), mouth = std::hypot(x * 0.55, (y - 46) * 1.1);
        if (y < 9) c = paint * (y < 2 ? 0.5 : y < 5 ? 1.25 : 0.9);                                                      // a painted brow
        if (std::fabs(y - 14 + x * 0.22) < 2.4) c = P3{36, 20, 14};
        if (eye < 9.5) c = eye < 3 ? P3{255, 226, 90} : eye < 6.5 ? P3{30, 14, 10} : paint;
        if (x < 6.5 && y > 16 && y < 38) c = c * (x < 2.5 ? 1.35 : 0.72);                                               // the nose
        if (mouth < 11.5) c = mouth > 9.2 ? P3{40, 20, 14} : std::fmod(u + 0.5, 8.0) < 1.5 || std::fabs(y - 46.0) < 1.2 ? P3{60, 30, 20} : P3{244, 230, 186};
        if (x > 27.5 && (y / 6) & 1) c = paint;
        return rgb(c * (y > 60 ? 0.4 : 1.0));
    });
    t.thatch = add_texture(w, 6, 6, true, [](int u, int v) {      // straw, in layers that hang over each other
        const int y = (v + int(5 * hash(u / 2, 0, 191))) & 31;
        double t = 0.12 + 0.5 * hash(u, v / 24, 192) + 0.45 * (31 - y) / 31.0 - (y > 27 ? 0.4 : 0);
        return rgb(painted(std::clamp(t, 0.0, 1.0), {62, 44, 22}, {170, 128, 58}, {240, 206, 120}));
    });
    t.planks = add_texture(w, 6, 6, true, [](int u, int v) {
        const int y = v & 15;
        double t = 0.3 + 0.24 * hash(0, v / 16, 201) + 0.34 * strokes(u / 3, v, 64, 14, 202) + (y < 1 ? -0.6 : y < 3 ? 0.22 : y > 14 ? -0.2 : 0);
        if (std::hypot((u & 63) - 5.0, y - 8.0) < 1.7) t = 0;
        return rgb(painted(std::clamp(t, 0.0, 1.0), {44, 30, 24}, {142, 104, 66}, {216, 180, 124}));
    });
    t.vine = add_texture(w, 6, 7, true, [](int u, int v) {        // strands of different length, leaves on both sides
        double best = 9, t = 0;
        for (int i = 0; i < 6; i++) {
            const double x0 = 5.5 + 10.6 * i + 2.5 * std::sin(v / 13.0 + 2 * i), end = 60 + 66 * hash(i, 0, 211);
            if (v > end) continue;
            const double y = std::fmod(v + 5.0 * i, 11.0) - 5.5, x = std::fabs(u - x0), leaf = std::hypot((x - 3) * 0.75, y - 0.6 * (x - 3)) - 3.4 * std::min(1.0, (end - v) / 12 + 0.5);
            if (std::min(leaf, x - 0.9) < best) best = std::min(leaf, x - 0.9), t = 0.5 - 0.1 * y + 0.12 * (i % 3);
        }
        P3 c = painted(std::clamp(t, 0.0, 1.0), {16, 62, 26}, {66, 132, 36}, {176, 208, 78});
        return argb4(best < 0 ? 255 : 0, c.x, c.y, c.z);
    }, TEX_4444);
    t.tree = add_texture(w, 7, 7, true, [](int u, int v) {        // a giant of the jungle: a bare trunk, crowns in storeys, things that hang from them
        const double x = u - 63.5;
        double t = 0, in = -9;
        const double trunk = 4.6 + 9 * std::pow(std::max(0.0, (v - 84) / 44.0), 2) - std::fabs(x + 3 * std::sin(v / 26.0));
        P3 c;
        if (trunk > 0 && v > 30) in = 1, c = painted(std::clamp(0.45 - 0.05 * x + 0.3 * (strokes(u * 2, v / 2, 128, 20, 221) - 0.5), 0.0, 1.0), {40, 34, 28}, {112, 92, 66}, {180, 158, 112});
        static const double crown[7][4] = {{0, 24, 34, 17}, {-34, 38, 25, 12}, {35, 34, 26, 13}, {-14, 14, 25, 12}, {18, 13, 23, 11}, {-20, 56, 19, 8}, {27, 58, 17, 8}};
        for (const auto& k : crown) {
            const double dx = (x - k[0]) / k[2], dy = (v - k[1]) / k[3], d = 1 - std::hypot(dx, dy) + 0.5 * (strokes(u, v, 128, 16, 222) - 0.55);
            if (d > 0) in = 1, t = 0.42 - 0.5 * dy + 0.45 * (strokes(u, v, 128, 22, 225) - 0.4), c = painted(std::clamp(t, 0.0, 1.0), {12, 50, 26}, {58, 118, 36}, {172, 202, 76});
            else if (in < 0 && dy > 0 && std::fabs(dx) < 0.85 && hash(u / 2, int(k[0]) + 64, 227) > 0.72 && v < k[1] + k[3] * 0.6 + 26 * hash(u / 2, 3, 228)) in = 1, c = {40, 84, 34};
        }
        return argb4(in > 0 ? 255 : 0, c.x, c.y, c.z);
    }, TEX_4444);
    return t;
}

// ---- how things look: the pipelines ------------------------------------------------
enum Kind { SOLID, LEAF, BLENDED };       // opaque; opaque with holes, by an alpha test; blended. Drawn in this order
struct Look {
    gpu::Pipeline pipeline;
    Kind kind = SOLID;
};
Material of(const Texture& t) {
    Material m;
    m.texture = true, m.tex = t, m.mip = m.trilinear = t.levels, m.fog = true;
    return m;
}
void over(Material& m, const Texture& t, int blend, int pair, int scale = 0) {      // a second texture
    Material two = of(t);
    two.blend = blend, two.pair = pair, two.scale = scale;
    if (blend == BLEND_ALPHA) two.no_tex_alpha = true;
    else two.no_vtx_alpha = true;
    m.second = std::make_shared<const Material>(two);
}
// All of the scene's looks, for what is above the water or for what the water mirrors, with something left out or not (the seed's thousands).
struct Looks {
    struct Stone {
        Look plain, detailed;             // the second with a detail texture, for what is near
    };
    Look sky, sun, grass, rock, shallows, lit_slabs, lit_blocks, gold, banner, bark, frond, fern, straw, wood, fringe, tree, shadow, water, flame, glow, smoke,
        runes, shaft, crystal;
    Stone blocks, slabs, totem, planks, marble;

    Looks(gpu::Device& gpu, const Textures& tex, int without, bool mirrored) {
        auto make = [&](Material m, Kind kind = SOLID) {
            if (without == 1 || (mirrored && m.second && m.second->blend == BLEND_SIGNED)) m.second = nullptr;     // no fine detail through water
            auto filtered = [&](Material& t) {
                if (mirrored) t.mip_bias = 1;       // it is seen through moving water
                if (mirrored || kind == LEAF || without == 5) t.trilinear = false;
            };
            filtered(m);
            if (m.second) {
                Material two = *m.second;
                filtered(two), m.second = std::make_shared<const Material>(two);
            }
            if (without == 4) m.fog = false;
            m.persp_color = without != 3;
            return Look{gpu.create_pipeline({.material = m, .cull = gpu::Cull::none, .translucent = kind != SOLID}), kind};
        };
        auto with = [](Material m, auto change) {
            change(m);
            return m;
        };
        auto clamped = [](Material& m) { m.wrap_u = m.wrap_v = WRAP_CLAMP; };
        auto blended = [](Material& m, int blend) { m.blend = blend, m.depth_write = false; };

        sky = make(with(of(tex.sky), [](Material& m) { m.fog = false, m.combine = COMBINE_ADD, m.wrap_v = WRAP_CLAMP, m.trilinear = false; }));
        sun = make(with(of(tex.glow), [&](Material& m) { blended(m, BLEND_ADD), m.fog = false, m.combine = COMBINE_TEXTURE; }), BLENDED);
        auto ground = [&](const Texture& t) {
            return make(with(of(t), [&](Material& m) { over(m, tex.sand, BLEND_ALPHA, 1), m.color_last = true, m.combine = COMBINE_MODULATE2; }));
        };
        grass = ground(tex.grass), rock = ground(tex.rock);
        shallows = make(with(of(tex.sand), [&](Material& m) { blended(m, BLEND_ALPHA), m.combine = COMBINE_MODULATE2; }), BLENDED);

        auto stone = [&](const Texture& t, int scale) {
            Material m = of(t);
            m.combine = COMBINE_MODULATE2;
            const Look plain = make(m);
            over(m, tex.detail, BLEND_SIGNED, 0, scale);
            return Stone{plain, make(m)};
        };
        blocks = stone(tex.blocks, 2), slabs = stone(tex.slabs, 2), totem = stone(tex.totem, 2), planks = stone(tex.planks, 2), marble = stone(tex.marble, 1);
        auto lit = [&](const Texture& t) {        // with a light map
            return make(with(of(t), [&](Material& m) { m.combine = COMBINE_TEXTURE, over(m, tex.light, BLEND_MODULATE2, 1); }));
        };
        lit_slabs = lit(tex.slabs), lit_blocks = lit(tex.blocks);
        gold = make(with(of(tex.gold), [&](Material& m) { over(m, tex.mirror, BLEND_ADD, 1); }));
        banner = make(with(of(tex.emblem), [&](Material& m) { m.combine = COMBINE_DECAL, clamped(m), over(m, tex.weave, BLEND_SIGNED, 1); }));      // the emblem over the cloth's colour

        bark = make(with(of(tex.bark), [](Material& m) { m.combine = COMBINE_SIGNED; }));
        auto leaf = [&](const Texture& t) {
            return make(with(of(t), [&](Material& m) { m.alpha_ref = 110, m.combine = COMBINE_MODULATE2, clamped(m); }), LEAF);
        };
        frond = leaf(tex.frond), fern = leaf(tex.fern), tree = leaf(tex.tree);
        fringe = make(with(of(tex.vine), [](Material& m) { m.alpha_ref = 110, m.combine = COMBINE_MODULATE2, m.wrap_v = WRAP_CLAMP; }), LEAF);
        auto bright = [](Material& m) { m.combine = COMBINE_MODULATE2; };
        straw = make(with(of(tex.thatch), bright)), wood = make(with(of(tex.planks), bright));

        shadow = make(with(of(tex.shadow), [&](Material& m) { blended(m, BLEND_MODULATE), m.depth_bias = -40, clamped(m); }), BLENDED);
        water = make(with(of(tex.water), [&](Material& m) {
            blended(m, BLEND_ALPHA), m.combine = COMBINE_MODULATE2;
            over(m, tex.ripples, BLEND_ADD, 1);
            Material two = *m.second;
            m.trilinear = two.trilinear = false, m.mip_bias = two.mip_bias = 0.3;     // one MIP level of each: both in one clock
            m.second = std::make_shared<const Material>(two);
        }), BLENDED);

        flame = make(with(of(tex.flame), [&](Material& m) { blended(m, BLEND_ADD), clamped(m); }), BLENDED);
        glow = make(with(of(tex.glow), [&](Material& m) { blended(m, BLEND_ADD), clamped(m), m.combine = COMBINE_TEXTURE; }), BLENDED);
        smoke = make(with(of(tex.smoke), [&](Material& m) { blended(m, BLEND_ALPHA), clamped(m), m.combine = COMBINE_MODULATE2; }), BLENDED);
        runes = make(with(of(tex.runes), [&](Material& m) { blended(m, BLEND_ADD), m.depth_bias = -6; }), BLENDED);
        shaft = make(with(Material{}, [&](Material& m) { blended(m, BLEND_ADD), m.fog = true; }), BLENDED);
        crystal = make(with(of(tex.detail), [&](Material& m) { blended(m, BLEND_ALPHA), m.combine = COMBINE_ADD; }), BLENDED);
    }
};

// ---- drawing ----------------------------------------------------------------------
struct V {
    P3 p, c{128, 128, 128};     // where, and the vertex colour
    double a = 255, u = 0, v = 0, u2 = 0, v2 = 0;
};

// Gathers polygons into batches: what comes one after the other with one look is one indexed draw. Each kind has a command list of its own.
struct Painter {
    P3 eye, right, up, ahead;
    int without = 0;                     // the seed's thousands
    bool mirrored = false;               // what the water mirrors: upside down below it
    std::array<gpu::CommandList, 3> lists;

    // From here on, or the water's picture of it.
    void look_at(bool mirror) {
        flush();
        mirrored = mirror;
        for (int kind : {SOLID, LEAF, BLENDED}) {
            gpu::CommandList& list = lists[size_t(kind)];
            list.set_camera({.eye = vec(eye), .right = vec(right), .up = vec(up), .ahead = vec(ahead), .focal = FOCAL, .near = NEAR, .far = FAR});
            list.set_model(mirror ? gpu::Model{.y = {0, -1, 0}} : gpu::Model{});
            list.set_tint(mirror && kind != BLENDED ? 0.86 : 1);
        }
    }
    P3 seen_from() const { return mirrored ? P3{eye.x, -eye.y, eye.z} : eye; }

    // An object: what is given to it next are its vertices, then its polygons of so many corners.
    void use(const Look& look, int corners) {
        kind = look.kind;
        Batch& b = batch[size_t(kind)];
        if (b.pipeline == look.pipeline && b.corners == corners) return;
        flush(kind);
        b.pipeline = look.pipeline, b.corners = corners;
    }
    uint16_t vertex(const V& v) {
        Batch& b = batch[size_t(kind)];
        b.vertices.push_back({vec(v.p), vec(v.c), v.a, v.u, v.v, v.u2, v.v2});
        return uint16_t(b.vertices.size() - 1);
    }
    P3 place(uint16_t i) const {
        const gpu::Vec3& p = batch[size_t(kind)].vertices[i].p;
        return {p.x, p.y, p.z};
    }
    double alpha(uint16_t i) const { return batch[size_t(kind)].vertices[i].alpha; }
    // A flat shape with corners in order; `out` is where its front looks (nothing: it is seen from both sides).
    void polygon(std::initializer_list<uint16_t> corners, P3 out = {}) { polygon(std::span(corners.begin(), corners.size()), out); }
    void polygon(std::span<const uint16_t> corners, P3 out = {}) {
        if (dot(out, out) > 0 && dot(out, seen_from() - place(corners[0])) <= 0) return;
        std::vector<uint16_t>& to = batch[size_t(kind)].indices;
        to.insert(to.end(), corners.begin(), corners.end());
    }
    // One with vertices of its own.
    void shape(const Look& look, std::span<const V> corners, P3 out = {}) {
        if (dot(out, out) > 0 && dot(out, seen_from() - corners[0].p) <= 0) return;
        use(look, int(corners.size()));
        std::vector<uint16_t> named;
        for (const V& v : corners) named.push_back(vertex(v));
        polygon(named);
    }
    void shape(const Look& look, std::initializer_list<V> corners, P3 out = {}) { shape(look, std::span(corners.begin(), corners.size()), out); }
    // A square that looks at the eye.
    void sprite(const Look& look, P3 at, double w, double h, P3 colour, double alpha, double tu, double tv, double turn = 0) {
        const P3 x = right * std::cos(turn) + up * std::sin(turn), y = up * std::cos(turn) - right * std::sin(turn);
        const P3 a = x * (w / 2), b = P3{y.x, mirrored ? -y.y : y.y, y.z} * (h / 2);
        const P3 a2{a.x, mirrored ? -a.y : a.y, a.z};
        shape(look, {{at - a2 + b, colour, alpha, 0, 0}, {at + a2 + b, colour, alpha, tu, 0}, {at + a2 - b, colour, alpha, tu, tv}, {at - a2 - b, colour, alpha, 0, tv}});
    }
    void flush() {
        for (Kind k : {SOLID, LEAF, BLENDED}) flush(k);
    }

private:
    struct Batch {
        gpu::Pipeline pipeline;
        int corners = 0;
        std::vector<gpu::Vertex> vertices;
        std::vector<uint16_t> indices;
    };
    std::array<Batch, 3> batch;
    Kind kind = SOLID;

    static gpu::Vec3 vec(P3 p) { return {p.x, p.y, p.z}; }
    void flush(Kind k) {
        Batch& b = batch[size_t(k)];
        const bool left_out = (k == LEAF && without == 7) || (k == BLENDED && without == 2);
        if (!b.indices.empty() && !left_out) {
            lists[size_t(k)].set_pipeline(b.pipeline);
            lists[size_t(k)].draw_indexed(b.vertices, b.indices, b.corners);
        }
        b = {};
    }
};

// ---- the eye ----------------------------------------------------------------------
struct Key {
    double seconds;       // until the next
    P3 at, to;
};
const Key KEYS[8] = {{1.2, {10.5, 1.2, -22}, {-1, 3.6, 0}},   {1.2, {5.2, 2.5, -14.2}, {-0.2, 3.7, 0}}, {1.35, {1.5, 3.7, -7}, {-0.6, 3.7, 0.4}},
                     {1.35, {1.75, 3.7, -0.8}, {-2.4, 3.6, 1.2}}, {1.25, {-0.3, 3.9, 6.3}, {-7.5, 3.4, 5.6}}, {1.15, {-8, 4.6, 13}, {-2.5, 3, 3}},
                     {1.2, {-15.5, 3.4, 3}, {-1, 3.2, -1}},   {1.3, {-8.5, 1.6, -18.5}, {0, 3.7, -2}}};
// Through all keys in turn and back to the first, without a corner in the path or in its speed.
std::array<P3, 2> camera(double t) {
    t = std::fmod(t + SECONDS, SECONDS);
    int i = 0;
    while (i < 7 && t >= KEYS[i].seconds) t -= KEYS[i++].seconds;
    const Key &before = KEYS[(i + 7) % 8], &a = KEYS[i], &b = KEYS[(i + 1) % 8], &after = KEYS[(i + 2) % 8];
    const double h = a.seconds, s = std::min(t / h, 1.0), s2 = s * s, s3 = s2 * s;
    auto through = [&](P3 Key::*w) {
        P3 da = (b.*w - before.*w) * (h / (before.seconds + h)), db = (after.*w - a.*w) * (h / (h + b.seconds));
        return a.*w * (2 * s3 - 3 * s2 + 1) + da * (s3 - 2 * s2 + s) + b.*w * (3 * s2 - 2 * s3) + db * (s3 - s2);
    };
    return {through(&Key::at), through(&Key::to)};
}

// ---- the scene ---------------------------------------------------------------------
P3 sky_colour(double azimuth, double height) {      // height: 0 the horizon, 1 straight up
    double to_sun = 0.5 + 0.5 * std::cos(azimuth - std::atan2(SUN.z, SUN.x));
    P3 low = mix(P3{146, 208, 206}, P3{255, 226, 160}, to_sun * to_sun), middle = mix(P3{62, 146, 200}, P3{128, 180, 192}, to_sun * to_sun), high{20, 78, 160};
    return height < 0.3 ? mix(low, middle, height / 0.3) : mix(middle, high, (height - 0.3) / 0.7);
}

struct Lagoon {
    Painter& at;
    const Looks* look;             // above the water, or what it mirrors
    double phase;                  // 0 .. 1 over the ten seconds: everything comes round with it
    double fires[2];

    bool far_off(P3 p, double metres) const { return at.mirrored || length(p - at.eye) > metres; }     // less will do
    // Rings that follow the shore: 12.8 is where the water begins, whatever the direction.
    static P3 ring_at(double r, double a) {
        const double k = r * mix(shore_at(a) / 12.8, 1.0, smooth(16, 28, r)), x = k * std::cos(a), z = k * std::sin(a);
        return {x, ground(x, z), z};
    }

    double wave(int times, double shift = 0) const { return std::sin(TAU * (times * phase + shift)); }

    void sky() {
        at.use(look->sky, 4);
        const double rise[4] = {-0.02, 0.18, 0.5, 1.0}, R = 170;
        constexpr int AROUND = 16;
        auto corner = [&](int i, int k) {
            double a = TAU * i / AROUND, e = rise[k] * PI / 2;
            P3 d{std::cos(a) * std::cos(e), std::sin(e), std::sin(a) * std::cos(e)};
            return at.vertex({{at.eye.x + R * d.x, R * d.y, at.eye.z + R * d.z}, sky_colour(a, std::max(0.0, rise[k])), 255, 1024.0 * i / AROUND, 127.0 * (1 - std::max(0.0, rise[k]))});
        };
        uint16_t grid[AROUND + 1][4];
        for (int i = 0; i <= AROUND; i++)
            for (int k = 0; k < 4; k++) grid[i][k] = corner(i, k);
        for (int i = 0; i < AROUND; i++)
            for (int k = 0; k < 3; k++) at.polygon({grid[i][k], grid[i + 1][k], grid[i + 1][k + 1], k < 2 ? grid[i][k + 1] : grid[i + 1][k + 1]});      // the last ring: triangles
    }
    void sun() {
        const P3 p{at.eye.x + 100 * SUN.x, 100 * SUN.y, at.eye.z + 100 * SUN.z};
        at.sprite(look->sun, p, 46, 46, {}, 170, 32, 32);
        at.sprite(look->sun, p, 16, 16, {}, 255, 32, 32);
    }

    // A ring of ground between two of `radii`, `around` pieces.
    template <size_t R> void land(const std::array<double, R>& radii, int around, bool island) {
        at.use(island ? look->grass : look->rock, 3);
        std::vector<uint16_t> row[2];
        for (size_t k = 0; k < R; k++) {
            row[1] = std::move(row[0]), row[0].clear();
            for (int i = 0; i <= around; i++) {
                const auto [x, y, z] = ring_at(radii[k], TAU * (i % around + (k & 1) * 0.5) / around);
                const P3 n = ground_normal(x, z);
                V v{{x, at.mirrored ? std::max(y, 0.0) : y, z}};
                v.c = light(v.p, n, island ? sunlight({x, y + 0.1, z}) : 1, fires);
                if (island && y < 0.25) v.c = v.c * mix(0.62, 1.0, smooth(-0.1, 0.25, y));       // wet
                v.a = island ? 255 * (1 - smooth(0.5, 1.15, y + 0.5 * noise(x * 0.6 + 40, z * 0.6 + 40, 64, 7) - 0.25)) : 255 * (1 - smooth(-0.4, 1.2, y));
                const double k1 = island ? 26 : 7, k2 = island ? 22 : 14;
                v.u = x * k1, v.v = z * k1, v.u2 = x * k2, v.v2 = z * k2;
                row[0].push_back(at.vertex(v));
            }
            if (!k) continue;
            for (int i = 0; i < around; i++) {
                const uint16_t a = row[1][size_t(i)], b = row[1][size_t(i + 1)], c = row[0][size_t(i)], d = row[0][size_t(i + 1)];
                auto three = [&](uint16_t i0, uint16_t i1, uint16_t i2) {
                    const P3 p = at.place(i0), q = at.place(i1), r = at.place(i2);
                    if (at.mirrored && p.y <= 0 && q.y <= 0 && r.y <= 0) return;
                    if (island && std::max({std::fabs(p.x), std::fabs(q.x), std::fabs(r.x)}) < HALF_X && std::max({std::fabs(p.z), std::fabs(q.z), std::fabs(r.z)}) < HALF_Z) return;
                    P3 out = cross(q - p, r - p);
                    at.polygon({i0, i1, i2}, out.y < 0 ? out * -1 : out);
                };
                if (k & 1) three(a, b, c), three(b, d, c);
                else three(a, d, c), three(a, b, d);
            }
        }
    }

    // Sand under the water, which is lost to sight as it gets deeper.
    void shallows() {
        at.use(look->shallows, 3);
        constexpr int AROUND = 24;
        auto corner = [&](int i, int k) {
            const P3 p = ring_at(k ? 15.6 : 13.1, TAU * (i + k * 0.5) / AROUND);
            V v{p, light(p, {0, 1, 0}, 1, fires) * 0.62, k ? 0.0 : 255.0, p.x * 22, p.z * 22};
            return at.vertex(v);
        };
        uint16_t grid[AROUND + 1][2];
        for (int i = 0; i <= AROUND; i++) grid[i][0] = corner(i, 0), grid[i][1] = corner(i, 1);
        for (int i = 0; i < AROUND; i++) at.polygon({grid[i][0], grid[i + 1][0], grid[i][1]}), at.polygon({grid[i + 1][0], grid[i + 1][1], grid[i][1]});
    }

    // One side of something of stone: a grid of light at its corners is enough of one square.
    void side(P3 p, P3 along, P3 down, P3 out, double w, double h, const Looks::Stone& t, double scale, double scale_v = 0) {
        std::vector<V> s;
        for (int i = 0; i < 4; i++) {
            double x = i == 1 || i == 2 ? w : 0, y = i > 1 ? h : 0;
            V v{p + along * x + down * y};
            v.c = light(v.p, out, dot(out, SUN) > 0 ? sunlight(v.p + out * 0.05) : 0, fires), v.u = x * scale, v.v = y * (scale_v > 0 ? scale_v : scale);
            s.push_back(v);
        }
        at.shape(far_off(p, 12) ? t.plain : t.detailed, s, out);
    }
    void box(const Box& b, const Looks::Stone& t, double scale, bool top = true, bool bottom = false) {
        const P3 X{1, 0, 0}, Y{0, 1, 0}, Z{0, 0, 1}, l = b.low, h = b.high, d = h - l;
        side({l.x, h.y, l.z}, X, Y * -1, Z * -1, d.x, d.y, t, scale), side({l.x, h.y, h.z}, X, Y * -1, Z, d.x, d.y, t, scale);
        side({l.x, h.y, l.z}, Z, Y * -1, X * -1, d.z, d.y, t, scale), side({h.x, h.y, l.z}, Z, Y * -1, X, d.z, d.y, t, scale);
        if (top) side({l.x, h.y, l.z}, X, Z, Y, d.x, d.z, t, scale);
        if (bottom) side({l.x, l.y, l.z}, X, Z, Y * -1, d.x, d.z, t, scale);
    }
    // With a light map: part k of its texture.
    void lit_side(int k, const Look& t, P3 out, int across, int along) {
        const Part& q = PARTS[k];
        at.use(t, 4);
        auto corner = [&](int i, int j) {
            double x = q.w * i / across, y = q.h * j / along;
            V v{q.at + q.along * x + q.down * y};
            v.u = x * 32, v.v = y * 32, v.u2 = q.x + 0.5 + x * 8, v.v2 = q.y + 0.5 + y * 8;
            return at.vertex(v);
        };
        std::vector<uint16_t> row[2];
        for (int j = 0; j <= along; j++) {
            row[0] = std::move(row[1]), row[1].clear();
            for (int i = 0; i <= across; i++) row[1].push_back(corner(i, j));
            for (int i = 0; i < across && j; i++) at.polygon({row[0][size_t(i)], row[0][size_t(i + 1)], row[1][size_t(i + 1)], row[1][size_t(i)]}, out);
        }
    }

    void temple() {
        lit_side(0, look->lit_slabs, {0, 1, 0}, 2, 3);
        box({{-HALF_X, 1.2, -HALF_Z}, {HALF_X, FLOOR, HALF_Z}}, look->blocks, 32, false);
        for (int i = 0; i < 2 && !at.mirrored; i++) box({{-2, 1.0, -HALF_Z - 0.45 * (i + 1)}, {2.4, FLOOR - 0.3 * (i + 1), -HALF_Z - 0.45 * i}}, look->slabs, 32);
        lit_side(1, look->lit_blocks, {1, 0, 0}, 1, 1), lit_side(2, look->lit_blocks, {-1, 0, 0}, 1, 1);
        side({WALL.low.x, WALL.high.y, WALL.low.z}, {1, 0, 0}, {0, 0, 1}, {0, 1, 0}, 0.3, 2.4, look->blocks, 32);
        for (const Box& b : BEAMS) box(b, look->blocks, 32, true, true);

        for (const Column& c : COLUMNS) {
            const int SIDES = far_off({c.x, 4, c.z}, 14) ? 5 : 8;
            const Look& marble = far_off({c.x, 4, c.z}, 12) ? look->marble.plain : look->marble.detailed;
            auto corner = [&](int i, double y, double r) {
                double a = TAU * (i + 0.5) / SIDES;
                P3 n{std::cos(a), 0, std::sin(a)};
                V v{{c.x + r * n.x, y, c.z + r * n.z}};
                v.c = light(v.p, n, dot(n, SUN) > 0 ? sunlight(v.p + n * 0.1) : 0, fires), v.u = 128.0 * i / SIDES, v.v = (c.top - y) * 32;
                return v;
            };
            at.use(marble, 4);
            uint16_t rim[9][2];
            for (int i = 0; i <= SIDES; i++) rim[i][0] = at.vertex(corner(i, c.top, THICK * 0.86)), rim[i][1] = at.vertex(corner(i, FLOOR, THICK));
            for (int i = 0; i < SIDES; i++) {
                double a = TAU * (i + 1) / SIDES;
                at.polygon({rim[i][0], rim[i + 1][0], rim[i + 1][1], rim[i][1]}, {std::cos(a), 0.02, std::sin(a)});
            }
            const bool simple = far_off({c.x, 4, c.z}, 14);
            if (!simple) box({{c.x - 0.5, FLOOR, c.z - 0.5}, {c.x + 0.5, FLOOR + 0.22, c.z + 0.5}}, look->blocks, 32);
            if (c.top > 5 && simple) continue;
            if (c.top > 5) box({{c.x - 0.46, c.top - 0.24, c.z - 0.46}, {c.x + 0.46, c.top, c.z + 0.46}}, look->blocks, 32, false, true);
            else {
                std::vector<V> top;
                for (int i = 0; i < SIDES; i++) {
                    V v = corner(i, c.top, THICK * 0.86);
                    v.u = v.p.x * 32, v.v = v.p.z * 32, v.c = light(v.p, {0, 1, 0}, 1, fires), top.push_back(v);
                }
                at.shape(marble, top, {0, 1, 0});
            }
        }
        if (at.mirrored) return;
        for (const P3& f : FIRES) {
            const double r = 0.42, low = 1.5, high = f.y - 0.42;
            const P3 X{1, 0, 0}, Y{0, 1, 0}, Z{0, 0, 1};
            side({f.x - r, high, f.z - r}, X, Y * -1, Z * -1, 2 * r, high - low, look->totem, 32 / r, 128 / (high - low)), side({f.x - r, high, f.z + r}, X, Y * -1, Z, 2 * r, high - low, look->totem, 32 / r, 128 / (high - low));
            side({f.x - r, high, f.z - r}, Z, Y * -1, X * -1, 2 * r, high - low, look->totem, 32 / r, 128 / (high - low)), side({f.x + r, high, f.z - r}, Z, Y * -1, X, 2 * r, high - low, look->totem, 32 / r, 128 / (high - low));
            box({{f.x - 0.46, high, f.z - 0.46}, {f.x + 0.46, high + 0.14, f.z + 0.46}}, look->planks, 64);
        }
        box({{RING.x - 0.5, FLOOR, RING.z - 0.5}, {RING.x + 0.5, 2.6, RING.z + 0.5}}, look->blocks, 32);
    }

    // Gold that turns: the texture is lit, and the surroundings are added by where the eye's ray goes from there.
    void ring() {
        at.use(look->gold, 3);
        const bool simple = far_off(RING, 12);
        const int LONG = simple ? 12 : 18, ROUND = simple ? 5 : 8;
        const double turn = TAU * phase * 2, co = std::cos(turn), si = std::sin(turn), y = RING.y + 0.06 * wave(4);
        auto corner = [&](int i, int j) {
            const double a = TAU * i / LONG, b = TAU * j / ROUND, R = 0.82 + 0.2 * std::cos(b);
            auto place = [&](double u, double v, double w) { return P3{u * co - w * si, v, u * si + w * co}; };
            const P3 n = place(std::cos(a) * std::cos(b), std::sin(a) * std::cos(b), std::sin(b));
            V v{P3{RING.x, y, RING.z} + place(std::cos(a) * R, std::sin(a) * R, 0.2 * std::sin(b))};
            v.c = light(v.p, n, 0.9, fires) * 1.5, v.u = i * 288.0 / LONG, v.v = j * 64.0 / ROUND;
            const P3 look = unit(v.p - at.seen_from()), r = look - n * (2 * dot(look, n));
            const P3 e = unit(P3{dot(r, at.right), r.y, dot(r, at.ahead) * -1} + P3{0, 0, 1});
            v.u2 = 32 + 30 * e.x, v.v2 = 32 - 30 * e.y;
            return std::pair{v, n};
        };
        std::vector<std::pair<uint16_t, P3>> grid;            // the vertex and its normal
        for (int i = 0; i <= LONG; i++)
            for (int j = 0; j <= ROUND; j++) {
                auto [v, n] = corner(i, j);
                grid.push_back({at.vertex(v), n});
            }
        for (int i = 0; i < LONG; i++)
            for (int j = 0; j < ROUND; j++) {
                auto there = [&](int di, int dj) { return grid[size_t((i + di) * (ROUND + 1) + j + dj)]; };
                const auto a = there(0, 0), b = there(1, 0), c = there(1, 1), d = there(0, 1);
                auto three = [&](const auto& p, const auto& q, const auto& r) {
                    at.polygon({p.first, q.first, r.first}, cross_out(at.place(p.first), at.place(q.first), at.place(r.first), p.second + q.second + r.second));
                };
                three(a, b, c), three(a, c, d);
            }
    }
    static P3 cross_out(P3 a, P3 b, P3 c, P3 like) {
        P3 n = cross(b - a, c - a);
        return dot(n, like) < 0 ? n * -1 : n;
    }

    void banners() {
        at.use(look->banner, 3);
        for (int k = 0; k < 2; k++) {
            constexpr int ACROSS = 3, DOWN = 4;
            const double x0 = k ? 3.0 : -3.0;
            auto corner = [&](int i, int j) {
                const double s = double(i) / ACROSS, t = double(j) / DOWN, swing = t * (0.16 * std::sin(TAU * (6 * phase + 0.8 * s - 0.5 * t + 0.3 * k)) + 0.08 * wave(5, 0.7 * t));
                V v{{x0 + swing, 5.95 - 2.5 * t, 2.1 + 1.8 * s}};
                const double fold = 0.8 + 0.5 * std::cos(TAU * (6 * phase + 0.8 * s - 0.5 * t + 0.3 * k)) * (0.3 + 0.7 * t);
                v.c = (k ? P3{176, 52, 30} : P3{22, 116, 124}) * fold, v.u = 64 * s, v.v = 88 * t - 8, v.u2 = 160 * s, v.v2 = 220 * t;
                return at.vertex(v);
            };
            uint16_t grid[DOWN + 1][ACROSS + 1];
            for (int j = 0; j <= DOWN; j++)
                for (int i = 0; i <= ACROSS; i++) grid[j][i] = corner(i, j);
            for (int j = 0; j < DOWN; j++)
                for (int i = 0; i < ACROSS; i++) at.polygon({grid[j][i], grid[j][i + 1], grid[j + 1][i + 1]}), at.polygon({grid[j][i], grid[j + 1][i + 1], grid[j + 1][i]});
        }
    }

    struct Palm {
        double x, z, tall, lean, to;
    };
    static constexpr Palm PALMS[7] = {{9.3, -6.2, 5.6, 1.5, 5.6}, {10.6, 2.0, 6.4, 1.8, 0.4}, {7.6, 7.6, 5.2, 1.3, 1.1}, {2.6, 10.6, 6.2, 1.7, 1.7}, {-9.6, 4.6, 5.4, 1.6, 2.7}, {-8.8, -5.4, 6.6, 1.9, 3.9}, {-3.4, -10.6, 4.8, 1.5, 4.4}};
    void palms() {
        for (int n = 0; n < 7; n++) {
            const Palm& p = PALMS[n];
            // On the far side the island hides what the water would mirror.
            if (at.mirrored && std::hypot(p.x - at.eye.x, p.z - at.eye.z) > std::hypot(at.eye.x, at.eye.z) + 1) continue;
            const double foot = ground(p.x, p.z) - 0.15, blow = 0.12 * wave(3, 0.13 * n) + 0.05 * wave(7, 0.31 * n);
            auto middle = [&](double t) { return P3{p.x + (p.lean * t * t + blow * t * t) * std::cos(p.to), foot + p.tall * t, p.z + (p.lean * t * t + blow * t * t) * std::sin(p.to)}; };
            const bool simple = far_off({p.x, 3, p.z}, 11);
            const int SIDES = simple ? 3 : 5, UP = simple ? 2 : 4;
            auto corner = [&](int i, int j) {
                const double a = TAU * i / SIDES, t = double(j) / UP, r = 0.27 - 0.13 * t + 0.12 * (1 - t) * (1 - t) * (1 - t);
                P3 d{std::cos(a), 0, std::sin(a)};
                V v{middle(t) + d * r};
                v.c = light(v.p, d, 1, fires) * 0.9 + P3{24, 28, 18}, v.u = 32.0 * i / SIDES * 2, v.v = 256.0 * j / UP;
                return at.vertex(v);
            };
            at.use(look->bark, 3);
            uint16_t trunk[5][6];
            for (int j = 0; j <= UP; j++)
                for (int i = 0; i <= SIDES; i++) trunk[j][i] = corner(i, j);
            for (int j = 0; j < UP; j++)
                for (int i = 0; i < SIDES; i++) {
                    double a = TAU * (i + 0.5) / SIDES;
                    at.polygon({trunk[j][i], trunk[j][i + 1], trunk[j + 1][i + 1]}, {std::cos(a), 0, std::sin(a)});
                    at.polygon({trunk[j][i], trunk[j + 1][i + 1], trunk[j + 1][i]}, {std::cos(a), 0, std::sin(a)});
                }
            const P3 top = middle(1);
            const int FRONDS = at.mirrored ? 6 : simple ? 7 : 8;
            const int PIECES = simple ? 2 : 3;
            for (int i = 0; i < FRONDS; i++) {
                const double a = TAU * (i + 0.3 * hash(n, i, 201)) / FRONDS, reach = 2.7 + 0.7 * hash(n, i, 202), lift = 0.6 + 0.6 * hash(n, i, 203), sway = 0.1 * wave(4, 0.1 * i + 0.2 * n);
                const P3 d{std::cos(a), 0, std::sin(a)}, wide{-d.z, 0, d.x};
                auto edge = [&](int k, int s) {
                    const double t = double(k) / PIECES;
                    V v{top + d * (reach * t) + P3{0, lift * 2 * t - (3.1 + sway) * t * t, 0} + wide * (s * 0.78 + sway * t) + P3{0, -0.22 * std::abs(s), 0}};
                    v.c = light(v.p, unit(P3{0, 1, 0} + d * (1.4 * t)), 1, fires) * (0.7 + 0.45 * t), v.u = 127 * t, v.v = 32 + 31.5 * s;
                    return at.vertex(v);
                };
                at.use(look->frond, 3);
                uint16_t rim[3][2];
                for (int k = 0; k < PIECES; k++) rim[k][0] = edge(k, -1), rim[k][1] = edge(k, 1);
                const uint16_t tip = edge(PIECES, 0);
                for (int k = 0; k < PIECES - 1; k++) at.polygon({rim[k][0], rim[k + 1][0], rim[k + 1][1]}), at.polygon({rim[k][0], rim[k + 1][1], rim[k][1]});
                at.polygon({rim[PIECES - 1][0], tip, rim[PIECES - 1][1]});
            }
        }
    }
    void ferns() {
        for (int n = 0; n < 30; n++) {
            const double a = TAU * (n + 0.7 * hash(n, 0, 211)) / 30, r = 7.7 + 2.6 * hash(n, 1, 211), x = r * std::cos(a), z = r * std::sin(a), y = ground(x, z), big = 0.85 + 0.8 * hash(n, 2, 211);
            if (y < 0.7 || (std::fabs(x) < HALF_X + 0.3 && std::fabs(z) < HALF_Z + 1.4) || (std::fabs(x - 3) < 1.8 && z < -7)) continue;
            const P3 c = light({x, y + 0.5, z}, {0, 1, 0}, sunlight({x, y + 0.4, z}), fires), d = unit({at.right.x, 0, at.right.z});
            const double sway = 0.06 * wave(5, 0.17 * n);
            auto corner = [&](double s, double t, double u, double v) { return V{{x + d.x * (s * big * 0.7 + sway * t), y - 0.08 + big * t, z + d.z * (s * big * 0.7 + sway * t)}, c * (0.6 + 0.5 * t), 255, u, v}; };
            at.shape(look->fern, {corner(-1, 1, 0, 0), corner(1, 1, 64, 0), corner(1, 0, 64, 64), corner(-1, 0, 0, 64)});
        }
    }

    // A hut of straw on the beach side of the temple, and the way to it from the water.
    void village() {
        const P3 Y{0, 1, 0};
        const P3 hut{7.9, ground(7.9, -1.6) + 0.35, -1.6};
        constexpr int SIDES = 8;
        auto round = [&](int i, double r, double y) {
            const double a = TAU * (i + 0.5) / SIDES;
            return hut + P3{r * std::cos(a), y, r * std::sin(a)};
        };
        const double tiers[2][4] = {{2.75, 2.1, 1.0, 3.7}, {1.45, 3.45, 0.0, 5.3}};       // radius and height below, above
        for (const auto& t : tiers)
            for (int i = 0; i < SIDES; i++) {
                const double a = TAU * (i + 1) / SIDES;
                const P3 n = unit({std::cos(a), 0.9, std::sin(a)});
                auto corner = [&](int k, double r, double y, double u, double v) { P3 p = round(k, r, y); return V{p, light(p, n, 1, fires), 255, u, v}; };
                std::vector<V> s = {corner(i, t[0], t[1], 0, 64), corner(i + 1, t[0], t[1], 64, 64)};
                if (t[2] > 0) s.push_back(corner(i + 1, t[2], t[3], 52, 0));
                s.push_back(corner(i, t[2], t[3], t[2] > 0 ? 12 : 32, 0));
                at.shape(look->straw, s);
            }
        for (int i = 0; i < SIDES; i++) {                 // the posts, and mats between some of them
            if (at.mirrored) break;
            const double a = TAU * (i + 1) / SIDES;
            const P3 n{std::cos(a), 0, std::sin(a)}, p = round(i, 1.95, 0), side_way{-0.09 * std::sin(a), 0, 0.09 * std::cos(a)};
            const P3 c = light(p + Y, n, 0.4, fires);
            at.shape(look->wood, {{p - side_way + Y * 2.7, c, 255, 0, 0}, {p + side_way + Y * 2.7, c, 255, 12, 0}, {p + side_way - Y * 0.6, c, 255, 12, 100}, {p - side_way - Y * 0.6, c, 255, 0, 100}});
            if (i % 8 == 3 || i % 8 == 4) continue;       // the door looks at the temple
            const P3 q = round(i + 1, 1.95, 0);
            at.shape(look->straw, {{p + Y * 1.25, c, 255, 0, 0}, {q + Y * 1.25, c, 255, 64, 0}, {q, c * 0.8, 255, 64, 50}, {p, c * 0.8, 255, 0, 50}});
        }
        std::vector<V> deck;
        for (int i = 0; i < SIDES; i++) {
            const P3 p = round(i, 2.1, 0);
            deck.push_back({p, light(p, Y, 0.3, fires), 255, p.x * 32, p.z * 32});
        }
        if (!at.mirrored) at.shape(look->wood, deck, Y);

        // The landing stage.
        box({{4.1, 0.5, -17.2}, {5.7, 0.62, -10.6}}, look->planks, 40, true, at.mirrored);
        for (int i = 0; i < (at.mirrored ? 2 : 6); i++) {
            const double x = i & 1 ? 5.76 : 4.04, z = -17 + 2.4 * (i / 2);
            box({{x - 0.11, -0.8, z - 0.11}, {x + 0.11, i < 2 ? 1.5 : 1.0, z + 0.11}}, look->planks, 64);
        }

        // What grows down from the beams of the temple.
        struct Hanging {
            P3 at, along;
            double wide, tall;
        };
        static const Hanging hang[8] = {{{-2.5, 6.05, -4.93}, {1, 0, 0}, 2.0, 1.9}, {{0.6, 6.05, -4.93}, {1, 0, 0}, 1.8, 1.2}, {{-2.52, 6.05, -1.2}, {0, 0, 1}, 1.9, 1.7}, {{-3.48, 6.05, -1.2}, {0, 0, 1}, 2.0, 2.4},
                                        {{3.48, 6.05, 2.0}, {0, 0, 1}, 1.7, 2.1}, {{-3.48, 6.05, 2.0}, {0, 0, 1}, 1.8, 1.5}, {{-2.82, 5.2, -4.1}, {0, 0, 1}, 1.5, 0.8}, {{2.52, 6.05, 1.2}, {0, 0, 1}, 1.6, 1.0}};
        for (int i = 0; i < 8 && !at.mirrored; i++) {
            const Hanging& h = hang[i];
            const P3 out{h.along.z, 0, h.along.x}, swing = out * (0.09 * wave(3, 0.21 * i)) + h.along * (0.07 * wave(2, 0.37 * i)), c = light(h.at + out * 0.2, out, 0.8, fires) + P3{20, 26, 14};
            const P3 end = h.at - Y * h.tall + swing;
            at.shape(look->fringe, {{h.at, c, 255, 0, 0}, {h.at + h.along * h.wide, c, 255, 64, 0}, {end + h.along * h.wide, c * 0.8, 255, 64, 127}, {end, c * 0.8, 255, 0, 127}});
        }
    }
    // The jungle behind the water: tall trees that always look at the eye. The water does not mirror them: that took 0.4 ms.
    void jungle() {
        constexpr int TREES = 19;
        for (int i = 0; i < TREES; i++) {
            const double a = TAU * (i + 0.6 * hash(i, 0, 231)) / TREES, r = 42 + 6 * hash(i, 1, 231), tall = 13 + 7 * hash(i, 2, 231), wide = tall * 0.5;
            const P3 foot{r * std::cos(a), ground(r * std::cos(a), r * std::sin(a)) - 0.4, r * std::sin(a)}, d = unit(cross({0, 1, 0}, P3{foot.x - at.eye.x, 0, foot.z - at.eye.z})) * (hash(i, 3, 231) < 0.5 ? wide : -wide);
            const P3 c = P3{112, 124, 104} + P3{34, 26, 4} * hash(i, 4, 231);
// The crowns are wide and the trunk is not: two parts, or most of its pixels would be holes.
            auto part = [&](double left, double right, double top, double bottom) {
                auto corner = [&](double u, double v) { return V{foot + d * (2 * u - 1) + P3{0, tall * (1 - v), 0}, c * mix(1.12, 0.75, v), 255, 128 * u, 128 * v}; };
                at.shape(look->tree, {corner(left, top), corner(right, top), corner(right, bottom), corner(left, bottom)});
            };
            part(0.02, 0.98, 0.02, 0.52), part(0.39, 0.61, 0.52, 1);
        }
    }

    // What lies on the ground takes light away from it.
    void shadows() {
        at.use(look->shadow, 3);
        for (const Palm& p : PALMS) {
            const double x0 = p.x - SUN.x * 0.9, z0 = p.z - SUN.z * 0.9, big = 1.7;
            auto corner = [&](int i, int j) {
                double x = x0 + big * (i - 1), z = z0 + big * (j - 1);
                return at.vertex({{x, ground(x, z) + 0.1, z}, {255, 255, 255}, 255, 16.0 * i, 16.0 * j});
            };
            uint16_t grid[3][3];
            for (int j = 0; j < 3; j++)
                for (int i = 0; i < 3; i++) grid[j][i] = corner(i, j);
            for (int j = 0; j < 2; j++)
                for (int i = 0; i < 2; i++) at.polygon({grid[j][i], grid[j][i + 1], grid[j + 1][i + 1]}), at.polygon({grid[j][i], grid[j + 1][i + 1], grid[j + 1][i]});
        }
    }

    void water() {
        at.use(look->water, 3);
        const double radii[7] = {12.6, 13.6, 15.2, 18, 23, 31, 43};
        constexpr int AROUND = 24;
        auto corner = [&](int i, int k) {
            const auto [x, y, z] = ring_at(radii[k], TAU * (i + (k & 1) * 0.5) / AROUND);
            V v{{x, 0, z}};
            // Shallow: the ground is seen. Seen from above: its own colour; at a flat angle: what it mirrors.
            const double deep = (k > 2 ? 1.0 : smooth(-0.05, 0.5, -y)), steep = at.eye.y / length(at.eye - v.p);
            v.a = 255 * deep * mix(0.46, 0.8, smooth(0.04, 0.5, steep));
            v.c = mix(P3{128, 128, 128}, P3{112, 132, 132}, smooth(0, 0.4, steep));
            v.u = x * 12 + 128 * phase, v.v = z * 12 + 128 * phase, v.u2 = x * 17 - 256 * phase, v.v2 = z * 17 + 128 * phase;
            return at.vertex(v);
        };
        uint16_t grid[7][AROUND + 1];
        for (int k = 0; k < 7; k++)
            for (int i = 0; i <= AROUND; i++) grid[k][i] = corner(i, k);
        for (int k = 0; k < 6; k++)
            for (int i = 0; i < AROUND; i++) {
                const uint16_t a = grid[k][i], b = grid[k][i + 1], c = grid[k + 1][i], d = grid[k + 1][i + 1];
                auto three = [&](uint16_t p, uint16_t q, uint16_t r) { if (at.alpha(p) + at.alpha(q) + at.alpha(r) > 0) at.polygon({p, q, r}); };
                if (k & 1) three(a, d, c), three(a, b, d);
                else three(a, b, c), three(b, d, c);
            }
    }

    // What shines or drifts, the farthest first.
    void air() {
        struct Thing {
            double away;
            std::function<void()> draw;
        };
        std::vector<Thing> things;
        auto add = [&](P3 p, std::function<void()> draw) { things.push_back({length(p - at.eye), std::move(draw)}); };

        for (int f = 0; f < 2; f++) {
            const P3 p = FIRES[f];
            add(p, [=, this] {
                for (int i = 0; i < 3; i++) {
                    const double k = 0.8 + 0.25 * wave(17 + 6 * i, 0.3 * i + 0.4 * f), h = (1.15 - 0.22 * i) * k;
                    at.sprite(look->flame, p + P3{0.07 * wave(11 + i, 0.4 * i), h / 2 - 0.42, 0}, 0.8 - 0.14 * i, h, {255, 230, 200}, 230, 64, 64, 0.1 * wave(13 + 2 * i, 0.2 * f));
                }
                at.sprite(look->glow, p, 2.6, 2.6, {}, 130 * fires[f], 32, 32);
            });
            for (int i = 0; i < 5; i++) {
                double age = std::fmod(3 * phase + i / 5.0 + 0.4 * f, 1.0);
                const P3 q = p + P3{0.9 * age * age + 0.12 * std::sin(TAU * age + i), 0.5 + 3.4 * age, -0.5 * age * age};
                add(q, [=, this] { at.sprite(look->smoke, q, 0.5 + 1.7 * age, 0.5 + 1.7 * age, mix(P3{190, 140, 80}, P3{104, 134, 116}, smooth(0, 0.4, age)), 120 * smooth(0, 0.15, age) * (1 - age), 64, 64, i + 0.8 * age); });
            }
        }
        {
            add({-2.8, 4, -3}, [=, this] {           // signs on the wall that come and go one after the other
                for (int i = 0; i < 4; i++) {
                    auto bright = [&](int k) { return 90 + 160 * smooth(0.1, 1, 0.5 + 0.5 * wave(3, -0.16 * k)); };
                    const double z0 = -4.0 + 0.5 * i, u = 32.0 * i;
                    V a{{-2.84, 4.35, z0}, {255, 255, 255}, bright(i), u, 0}, b{{-2.84, 4.35, z0 + 0.5}, {255, 255, 255}, bright(i + 1), u + 32, 0}, c = b, d = a;
                    c.p.y = d.p.y = 3.85, c.v = d.v = 32;
                    at.shape(look->runes, {a, b, c, d}, {1, 0, 0});
                }
            });
            for (int i = 0; i < 3; i++) {             // light that comes in between the columns: nothing at its rims and at its end
                const P3 from{-2.7, 5.9, -0.1 + 3 * i - 3 * (i == 2) + 0.6 * i}, d = SUN * -4.6;
                const P3 to = from + d;
                add(mix(from, to, 0.6), [=, this] {
                    const P3 w{0, 0, 0.62};
                    const double k = 84 + 16 * wave(2, 0.3 * i);
                    auto corner = [&](P3 p, double s, double a) { return V{p + w * s, {255, 232, 160}, a}; };
                    for (int s = -1; s <= 1; s += 2) at.shape(look->shaft, {corner(from, 0, k), corner(from, s, 0), corner(to, s * 1.3, 0), corner(to, 0, k * 0.15)});
                });
            }
            for (int i = 0; i < 10; i++) {            // fireflies
                const double a = TAU * hash(i, 0, 221) + 0.5 * wave(1 + i % 2, hash(i, 1, 221)), r = 4.4 + 7 * hash(i, 2, 221), x = r * std::cos(a), z = r * std::sin(a);
                const P3 p{x, std::max(ground(x, z), 0.0) + 0.5 + 1.8 * hash(i, 3, 221) + 0.3 * wave(3, hash(i, 4, 221)), z};
                add(p, [=, this] { at.sprite(look->glow, p, 0.26, 0.26, {}, 130 + 120 * wave(5 + i % 5, hash(i, 5, 221)), 32, 32); });
            }
        }
        for (int i = 0; i < 5; i++) {                 // crystals round the ring
            const double a = TAU * (phase + i / 5.0), turn = TAU * 3 * phase + i;
            const P3 p{RING.x + 1.05 * std::cos(a), RING.y - 0.75 + 0.14 * wave(3, 0.2 * i), RING.z + 1.05 * std::sin(a)};
            add(p, [=, this] {
                const P3 tip[2] = {{0, 0.3, 0}, {0, -0.3, 0}};
                for (int up = 0; up < 2; up++)
                    for (int s = 0; s < 4; s++) {
                        auto rim = [&](int k) { return P3{0.14 * std::cos(turn + PI / 2 * k), 0, 0.14 * std::sin(turn + PI / 2 * k)}; };
                        const P3 e[3] = {tip[up], rim(s), rim(s + 1)};
                        const P3 n = unit(e[0] * 0.5 + e[1] + e[2]), ray = unit(p - at.seen_from());
                        const double shine = std::pow(std::max(0.0, -dot(ray - n * (2 * dot(ray, n)), SUN * -1)), 6);
                        const P3 c = P3{-60, 60, 10} + P3{60, 60, 50} * std::max(0.0, dot(n, SUN)) + P3{190, 170, 140} * shine;
                        std::vector<V> f;
                        for (int k = 0; k < 3; k++) f.push_back({p + e[k], c, k ? 190.0 : 240.0, 20.0 * k, 30.0 * (k & 1)});
                        at.shape(look->crystal, f, n);
                    }
            });
        }
        std::stable_sort(things.begin(), things.end(), [](const Thing& a, const Thing& b) { return a.away > b.away; });
        for (const Thing& t : things) t.draw();
    }
};

}  // namespace

struct LagoonShow::Kept {
    Textures tex;
    std::array<std::array<std::unique_ptr<Looks>, 2>, 8> looks;      // [the seed's thousands][mirrored], made when first asked for
};

LagoonShow::LagoonShow(gpu::Device& gpu) : gpu_(gpu), kept_(std::make_unique<Kept>()) {
    kept_->tex = make_textures(gpu);
    gpu.set_background(rgb565(110, 160, 150));
    FogTable fog;
    for (int i = 0; i < 64; i++) {
        const double depth = i / 64.0, w = NEAR * FAR / (FAR - depth * (FAR - NEAR));      // how far away such a depth is
        fog[size_t(i)] = uint8_t(std::lround(176 * smooth(10, 80, w)));
    }
    gpu.set_fog(rgb565(134, 192, 176), fog);
}
LagoonShow::~LagoonShow() = default;

IndexedFrame LagoonShow::frame(unsigned seed) {
    Painter paint;
    paint.without = int(seed / 1000 % 8);
    const double t = (seed % 1000 % FRAMES) / 60.0;
    auto [eye, to] = camera(t);
    auto way = [](double s) { auto [e, a] = camera(s); return unit(P3{a.x - e.x, 0, a.z - e.z}); };
    const P3 w0 = way(t - 0.15), w1 = way(t + 0.15);
    const double roll = std::clamp(0.22 * (w0.x * w1.z - w0.z * w1.x) / 0.3, -0.12, 0.12);      // into the bend
    paint.eye = eye, paint.ahead = unit(to - eye);
    const P3 flat = unit(cross({0, 1, 0}, paint.ahead)), above = cross(paint.ahead, flat);
    paint.right = flat * std::cos(roll) + above * std::sin(roll), paint.up = above * std::cos(roll) - flat * std::sin(roll);

    auto& looks = kept_->looks[size_t(paint.without)];
    for (bool mirrored : {false, true})
        if (!looks[mirrored]) looks[mirrored] = std::make_unique<Looks>(gpu_, kept_->tex, paint.without, mirrored);

    Lagoon scene{paint, nullptr, t / SECONDS, {}};
    for (int f = 0; f < 2; f++) scene.fires[f] = 0.85 + 0.12 * scene.wave(19, 0.3 * f) + 0.1 * scene.wave(31, 0.7 * f) + 0.06 * scene.wave(47);

    const std::array<double, 7> island{3.7, 5.8, 7.8, 9.4, 10.8, 12.0, 13.1};
    const std::array<double, 4> hills{38, 45, 54, 66};
    for (bool mirrored : {true, false}) {
        if (mirrored && paint.without == 6) continue;
        paint.look_at(mirrored), scene.look = looks[mirrored].get();
        scene.sky(), scene.land(hills, 22, false), scene.land(island, 24, true);
        scene.temple(), scene.palms(), scene.village();
        if (!mirrored) scene.jungle();
        if (!mirrored) scene.ring(), scene.banners(), scene.ferns();
        // Translucent ones, in the order they are drawn: what is mirrored, the water over it, what is above the water.
        scene.sun();
        if (!mirrored) scene.shadows(), scene.shallows(), scene.water();
        if (!mirrored) scene.air();
    }
    paint.flush();
    return gpu_.submit({&paint.lists[SOLID], &paint.lists[LEAF], &paint.lists[BLENDED]});
}

// The same for the reference model (sim/ref_model/scenes.cpp): the frame's triangles as records.
std::vector<Record> scene_lagoon(unsigned seed, World& world) {
    static gpu::Device gpu;
    static LagoonShow show(gpu);
    show.frame(seed);
    world = gpu.resources();
    std::vector<Record> all;
    for (const Source& s : gpu.triangles()) {
        all.push_back(*setup(s.v[0], s.v[1], s.v[2], s.translucent, s.material));
        log_source(all.back(), s);
    }
    return all;
}

}  // namespace pvr
