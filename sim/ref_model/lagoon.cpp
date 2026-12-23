// The scene `lagoon`: a ruined temple on an island at dusk, to be looked at and to be measured. Eleven seconds in a closed loop, the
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
// The seed's thousands leave something out, to see what it costs: 1 the second textures, 2 what is translucent and not a leaf, 3 perspective of
// colour and alpha, 4 the fog, 5 trilinear filtering (bilinear then), 6 what the water mirrors, 7 the leaves.
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>

#include "scenes.hpp"
#include "setup.hpp"

namespace pvr {

std::vector<Record> scene_lagoon(unsigned seed, World& world);

namespace {

constexpr double PI = 3.14159265358979, TAU = 2 * PI, SECONDS = 11;
constexpr unsigned FRAMES = 660;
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
const P3 FIRES[2] = {{-2.3, 3.3, -6.9}, {2.9, 3.3, -6.9}};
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
    const double tall = 9 + 5 * std::sin(3 * a + 1) + 3 * std::sin(7 * a) + 2 * std::sin(13 * a + 2);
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
    P3 c = P3{66, 70, 96} * (0.62 + 0.38 * n.y) + P3{176, 118, 66} * (sun * std::max(0.0, dot(n, SUN)));
    for (int i = 0; i < 2; i++) {
        P3 to = FIRES[i] - p;
        double d = length(to);
        c = c + P3{150, 78, 26} * (fires[i] * (0.25 + 0.75 * std::max(0.0, dot(n, to) / d)) * 3.2 / (1.2 + d * d));
    }
    return c;
}

// ---- textures ---------------------------------------------------------------------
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
        std::vector<uint16_t> m(LM * LM, rgb565(70, 70, 90));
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
    Texture grass, sand, rock, slabs, blocks, marble, light, detail, gold, mirror, water, ripples, sky, bark, frond, fern, flame, smoke, glow, shadow, emblem, runes, weave;
};
Textures make_textures(World& w) {
    Textures t;
    t.grass = add_texture(w, 7, 7, true, [](int u, int v) {
        double n = cloudy(u, v, 128, 8, 1), f = hash(u, v / 2, 2);
        return rgb(58 + 70 * n + 26 * f, 92 + 72 * n + 34 * f, 34 + 26 * n);
    });
    t.sand = add_texture(w, 7, 7, true, [](int u, int v) {
        double n = cloudy(u, v, 128, 4, 11), f = hash(u, v, 12), wave = 0.5 + 0.5 * std::sin(TAU * (v / 16.0 + 0.6 * noise(u / 16.0, v / 16.0, 8, 13)));
        return rgb(176 + 30 * n + 16 * f + 14 * wave, 146 + 28 * n + 14 * f + 12 * wave, 98 + 26 * n + 12 * f + 8 * wave);
    });
    t.rock = add_texture(w, 7, 7, true, [](int u, int v) {
        double n = cloudy(u, v, 128, 4, 21), c = std::fabs(cloudy(u, v, 128, 6, 27) - 0.5) * 8;
        double k = (70 + 120 * n) * std::min(1.0, 0.55 + c);
        return rgb(k * 1.02, k * 0.94, k * 0.9);
    });
    t.slabs = add_texture(w, 7, 7, true, [](int u, int v) {
        int row = v / 32, x = (u + (row & 1) * 32) & 127, edge = std::min({x & 63, 63 - (x & 63), v & 31, 31 - (v & 31)});
        double k = 128 + 50 * hash(x / 64, row, 31) + 44 * (cloudy(u, v, 128, 8, 32) - 0.5) + 10 * hash(u, v, 33);
        if (edge < 2) k *= 0.5 + 0.2 * edge;
        double moss = smooth(0.55, 0.75, cloudy(u, v, 128, 4, 34));
        return rgb(mix(k * 1.04, 84, 0.6 * moss), mix(k, 112, 0.6 * moss), mix(k * 0.86, 56, 0.6 * moss));
    });
    t.blocks = add_texture(w, 7, 7, true, [](int u, int v) {
        int row = v / 32, x = (u + (row & 1) * 24) & 127, edge = std::min({x & 63, 63 - (x & 63), v & 31, 31 - (v & 31)});
        double k = 140 + 44 * hash(x / 64, row, 41) + 60 * (cloudy(u, v, 128, 8, 42) - 0.5);
        k *= edge < 2 ? 0.55 : edge < 4 ? 1.12 : 1;
        return rgb(k * 1.05, k * 0.95, k * 0.8);
    });
    t.marble = add_texture(w, 6, 7, true, [](int u, int v) {      // a column's: flutes, and drums one on the other
        double k = 172 + 34 * std::sin(TAU * u / 8.0) + 50 * (cloudy(u * 2, v, 128, 4, 51) - 0.5);
        if (v % 64 < 2) k *= 0.55;
        return rgb(k, k * 0.95, k * 0.84);
    });
    t.light = add_texture(w, 7, 7, false, light_texel);
    t.detail = add_texture(w, 6, 6, true, [](int u, int v) {
        double k = 128 + 48 * (cloudy(u, v, 64, 8, 61) - 0.5) + 14 * (hash(u, v, 62) - 0.5);
        return rgb(k, k, k);
    });
    t.gold = add_texture(w, 6, 6, true, [](int u, int v) {
        double k = 0.75 + 0.3 * cloudy(u, v, 64, 4, 71) - ((v % 16) < 2 ? 0.3 : 0) - ((u % 32) < 2 ? 0.2 : 0);
        return rgb(206 * k, 146 * k, 48 * k);
    });
    t.mirror = add_texture(w, 6, 6, true, [](int u, int v) {      // the surroundings on a ball: sky, a bright rim of the horizon, ground
        double y = 1 - v / 31.5, x = u / 31.5 - 1, n = 0.12 * noise(u / 8.0, 0, 8, 81), sun = std::exp(-((x + 0.45) * (x + 0.45) + (y - 0.35) * (y - 0.35)) * 26);
        double band = std::exp(-(y - n) * (y - n) * 34);
        return rgb(20 + 150 * band + 235 * sun, 22 + 84 * band + 200 * sun + 26 * std::max(0.0, y), 34 + 40 * band + 130 * sun + 66 * std::max(0.0, y));
    });
    t.water = add_texture(w, 7, 7, true, [](int u, int v) {
        double n = cloudy(u, v, 128, 4, 91), k = std::pow(1 - std::fabs(2 * cloudy(u, v, 128, 6, 95) - 1), 5);
        return rgb(18 + 26 * n + 40 * k, 66 + 50 * n + 60 * k, 84 + 56 * n + 60 * k);
    });
    t.ripples = add_texture(w, 7, 7, true, [](int u, int v) {
        double k = std::pow(1 - std::fabs(2 * cloudy(u, v, 128, 5, 101) - 1), 12);
        return rgb(210 * k, 160 * k, 120 * k);
    });
    t.sky = add_texture(w, 8, 7, true, [](int u, int v) {        // clouds: to be added to the sky's colour; nothing at the top
        double n = 0, k = 0.5;
        for (int o = 0; o < 4; o++, k /= 2) n += k * noise(u * (4 << o) / 256.0, v * (10 << o) / 128.0, 4 << o, 111 + o);
        double c = smooth(0.5, 0.8, n) * smooth(0, 40, v) * (1 - smooth(108, 127, v));
        return rgb(120 * c, 66 * c, 56 * c);
    });
    t.bark = add_texture(w, 5, 6, true, [](int u, int v) {
        double k = 104 + 40 * hash(u / 2, v / 2, 121) - ((v % 8) < 2 ? 46 : 0);
        return rgb(k * 1.05, k * 0.84, k * 0.62);
    });
    t.frond = add_texture(w, 7, 6, true, [](int u, int v) {       // from the stem, u = 0, to the tip
        double x = u / 127.0, y = std::fabs(v - 31.5) / 31.5, wide = std::pow(std::sin(PI * std::min(1.0, 0.08 + 0.92 * x)), 0.6) * 0.97;
        double comb = std::fmod(u + 26 * y, 9.0) / 9;
        bool leaf = y < 0.05 + 0.02 * (1 - x) || (y < wide && comb < 0.74 - 0.3 * y);
        double k = 0.62 + 0.5 * comb + 0.12 * hash(u, v, 131);
        return argb4(leaf ? 255 : 0, 88 * k + 40 * y, 136 * k + 10 * y, 42 * k);
    }, TEX_4444);
    t.fern = add_texture(w, 6, 6, true, [](int u, int v) {
        double best = 9, y = (63 - v) / 63.0, k = 0;
        for (int i = 0; i < 9; i++) {                             // blades from the middle below, bent outwards
            double lean = (i - 4) * 0.2, x = 31.5 + 34 * lean * std::pow(y, 1.5) * 1.3 + (i - 4) * 1.6, tall = 0.96 - 0.09 * std::abs(i - 4) * (0.8 + 0.4 * hash(i, 0, 141));
            double d = std::fabs(u - x) - 3.4 * std::max(0.0, 1 - y / tall);
            if (y < tall && d < best) best = d, k = 0.6 + 0.5 * y + 0.12 * (i % 3);
        }
        return argb4(best < 0 ? 255 : 0, 84 * std::max(k, 0.7), 140 * std::max(k, 0.7), 46 * std::max(k, 0.7));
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
    t.emblem = add_texture(w, 6, 6, true, [](int u, int v) {      // a sun with rays
        double x = u - 31.5, y = v - 31.5, r = std::hypot(x, y), ray = std::cos(8 * std::atan2(y, x));
        double in = std::max(10 - r, std::min(r - 13, 21 + 6 * ray - r) * (ray > -0.2 ? 1 : -1));
        return argb4(std::clamp(in * 90, 0.0, 255.0), 250, 206, 96);
    }, TEX_4444);
    t.runes = add_texture(w, 7, 5, true, [](int u, int v) {       // eight signs in a row
        int k = u / 16, x = u % 16 - 8, y = v - 16;
        double d = std::min(std::fabs(double(x)), std::fabs(std::abs(x) + std::abs(y - (k % 3 - 1) * 4) - 5.0 - k % 2));
        if (k % 4 == 1) d = std::min(d, std::fabs(double(x) - y / 2.0));
        if (k % 4 == 2) d = std::min(d, std::fabs(std::hypot(x, y) - 6));
        double c = std::abs(y) > 11 ? 0 : std::clamp(1.9 - d, 0.0, 1.0);
        return rgb(90 * c, 230 * c, 255 * c);
    });
    t.weave = add_texture(w, 4, 4, true, [](int u, int v) {
        double k = 128 + ((u / 2 + v / 2) & 1 ? 16 : -16) + 12 * (hash(u, v, 171) - 0.5);
        return rgb(k, k, k);
    });
    return t;
}

// ---- drawing ----------------------------------------------------------------------
struct V {
    P3 p, c{128, 128, 128};     // where, and the vertex colour
    double a = 255, u = 0, v = 0, u2 = 0, v2 = 0;
};
V mix(const V& a, const V& b, double t) {
    return {mix(a.p, b.p, t), mix(a.c, b.c, t), mix(a.a, b.a, t), mix(a.u, b.u, t), mix(a.v, b.v, t), mix(a.u2, b.u2, t), mix(a.v2, b.v2, t)};
}

struct Painter {
    P3 eye, right, up, ahead;
    int without = 0;                     // the seed's thousands
    bool mirrored = false;               // what the water mirrors: upside down below it
    std::vector<Record> solid, leaves, blended;

    P3 seen_from() const { return mirrored ? P3{eye.x, -eye.y, eye.z} : eye; }
    // A flat shape with corners in order; `out` is where its front looks (nothing: it is seen from both sides).
    enum Kind { SOLID, LEAF, BLENDED };
    void shape(std::vector<V> s, Material m, Kind kind, P3 out = {}) {
        if (dot(out, out) > 0 && dot(out, seen_from() - s[0].p) <= 0) return;
        if ((kind == LEAF && without == 7) || (kind == BLENDED && without == 2)) return;
        for (V& v : s) {
            P3 p = mirrored ? P3{v.p.x, -v.p.y, v.p.z} : v.p;
            p = p - eye;
            v.p = {dot(p, right), dot(p, up), dot(p, ahead)};
            if (mirrored && kind != BLENDED) v.c = v.c * 0.86;
        }
        const double wide = SCREEN_W / 2 / FOCAL, tall = SCREEN_H / 2 / FOCAL;
        auto cut = [&](auto inside) {
            std::vector<V> kept;
            for (size_t i = 0; i < s.size(); i++) {
                const V &a = s[i], &b = s[(i + 1) % s.size()];
                double da = inside(a.p), db = inside(b.p);
                if (da >= 0) kept.push_back(a);
                if ((da >= 0) != (db >= 0)) kept.push_back(mix(a, b, da / (da - db)));
            }
            s = std::move(kept);
        };
        cut([](P3 e) { return e.z - NEAR; });
        cut([&](P3 e) { return e.z * wide - e.x; }), cut([&](P3 e) { return e.z * wide + e.x; });
        cut([&](P3 e) { return e.z * tall - e.y; }), cut([&](P3 e) { return e.z * tall + e.y; });
        if (s.size() < 3) return;
        if (without == 1 || (mirrored && m.second && m.second->blend == BLEND_SIGNED)) m.second = nullptr;     // no fine detail through water
        if (mirrored) m.trilinear = false;
        if (without == 4) m.fog = false;
        if (without == 5) m.trilinear = false;
        m.persp_color = without != 3;
        std::vector<Vertex> f;
        for (const V& v : s) {
            Vertex x{std::clamp(SCREEN_W / 2 + FOCAL * v.p.x / v.p.z, 0.0, double(SCREEN_W)), std::clamp(SCREEN_H / 2 - FOCAL * v.p.y / v.p.z, 0.0, double(SCREEN_H)),
                     FAR * (v.p.z - NEAR) / (v.p.z * (FAR - NEAR)), std::clamp(v.c.x, 0.0, 255.0), std::clamp(v.c.y, 0.0, 255.0), std::clamp(v.c.z, 0.0, 255.0), v.u, v.v, v.p.z, v.u2, v.v2};
            x.a = std::clamp(v.a, 0.0, 255.0);
            f.push_back(x);
        }
        auto& to = kind == SOLID ? solid : kind == LEAF ? leaves : blended;
        for (size_t i = 1; i + 1 < f.size(); i++) submit(to, f[0], f[i], f[i + 1], kind != SOLID, m);
    }
    // A square that looks at the eye.
    void sprite(P3 at, double w, double h, P3 colour, double alpha, double tu, double tv, const Material& m, double turn = 0) {
        const P3 x = right * std::cos(turn) + up * std::sin(turn), y = up * std::cos(turn) - right * std::sin(turn);
        const P3 a = x * (w / 2), b = P3{y.x, mirrored ? -y.y : y.y, y.z} * (h / 2);
        const P3 a2{a.x, mirrored ? -a.y : a.y, a.z};
        shape({{at - a2 + b, colour, alpha, 0, 0}, {at + a2 + b, colour, alpha, tu, 0}, {at + a2 - b, colour, alpha, tu, tv}, {at - a2 - b, colour, alpha, 0, tv}}, m, BLENDED);
    }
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

// ---- the eye ----------------------------------------------------------------------
struct Key {
    double seconds;       // until the next
    P3 at, to;
};
const Key KEYS[8] = {{1.25, {10.5, 1.1, -22}, {-1, 3.4, 0}},  {1.3, {5.2, 2.3, -14}, {-0.2, 3.7, 0}},   {1.5, {1.5, 3.7, -7}, {-0.6, 3.7, 0.4}},
                     {1.5, {1.75, 3.7, -0.8}, {-2.4, 3.6, 1.2}}, {1.4, {-0.3, 3.9, 6.3}, {-7.5, 3.4, 5.6}}, {1.3, {-8, 4.6, 13}, {-2.5, 3, 3}},
                     {1.35, {-15.5, 3.4, 3}, {-1, 3.2, -1}},  {1.4, {-8.5, 1.5, -18.5}, {0, 3.2, -2}}};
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
    P3 low = mix(P3{128, 92, 128}, P3{252, 150, 78}, to_sun * to_sun), middle = mix(P3{74, 72, 128}, P3{176, 110, 120}, to_sun * to_sun), high{30, 38, 88};
    return height < 0.3 ? mix(low, middle, height / 0.3) : mix(middle, high, (height - 0.3) / 0.7);
}

struct Lagoon {
    Painter& at;
    const Textures& tex;
    double phase;                  // 0 .. 1 over the eleven seconds: everything comes round with it
    double fires[2];

    bool far_off(P3 p, double metres) const { return at.mirrored || length(p - at.eye) > metres; }     // less will do
    // Rings that follow the shore: 12.8 is where the water begins, whatever the direction.
    static P3 ring_at(double r, double a) {
        const double k = r * mix(shore_at(a) / 12.8, 1.0, smooth(16, 28, r)), x = k * std::cos(a), z = k * std::sin(a);
        return {x, ground(x, z), z};
    }

    double wave(int times, double shift = 0) const { return std::sin(TAU * (times * phase + shift)); }

    void sky() {
        Material m = of(tex.sky);
        m.fog = false, m.combine = COMBINE_ADD, m.wrap_v = WRAP_CLAMP;
        const double rise[4] = {-0.02, 0.18, 0.5, 1.0}, R = 170;
        constexpr int AROUND = 16;
        auto corner = [&](int i, int k) {
            double a = TAU * i / AROUND, e = rise[k] * PI / 2;
            P3 d{std::cos(a) * std::cos(e), std::sin(e), std::sin(a) * std::cos(e)};
            return V{{at.eye.x + R * d.x, R * d.y, at.eye.z + R * d.z}, sky_colour(a, std::max(0.0, rise[k])), 255, 1024.0 * i / AROUND, 127.0 * (1 - std::max(0.0, rise[k]))};
        };
        for (int i = 0; i < AROUND; i++)
            for (int k = 0; k < 3; k++) at.shape(k < 2 ? std::vector<V>{corner(i, k), corner(i + 1, k), corner(i + 1, k + 1), corner(i, k + 1)} : std::vector<V>{corner(i, k), corner(i + 1, k), corner(i, k + 1)}, m, Painter::SOLID);
    }
    void sun() {
        Material m = of(tex.glow);
        m.fog = false, m.blend = BLEND_ADD, m.depth_write = false, m.combine = COMBINE_TEXTURE;
        const P3 p{at.eye.x + 100 * SUN.x, 100 * SUN.y, at.eye.z + 100 * SUN.z};
        at.sprite(p, 50, 50, {}, 150, 32, 32, m);
        at.sprite(p, 16, 16, {}, 255, 32, 32, m);
    }

    // A ring of ground between two of `radii`, `around` pieces.
    template <size_t R> void land(const std::array<double, R>& radii, int around, bool island) {
        Material m = of(island ? tex.grass : tex.rock);
        over(m, island ? tex.sand : tex.grass, BLEND_ALPHA, 1);
        m.color_last = true, m.combine = COMBINE_MODULATE2;
        std::vector<V> row[2];
        for (size_t k = 0; k < R; k++) {
            row[1] = std::move(row[0]), row[0].clear();
            for (int i = 0; i <= around; i++) {
                const auto [x, y, z] = ring_at(radii[k], TAU * (i % around + (k & 1) * 0.5) / around);
                const P3 n = ground_normal(x, z);
                V v{{x, at.mirrored ? std::max(y, 0.0) : y, z}};
                v.c = light(v.p, n, island ? sunlight({x, y + 0.1, z}) : 1, fires);
                if (island && y < 0.25) v.c = v.c * mix(0.62, 1.0, smooth(-0.1, 0.25, y));       // wet
                v.a = island ? 255 * (1 - smooth(0.5, 1.15, y + 0.5 * noise(x * 0.6 + 40, z * 0.6 + 40, 64, 7) - 0.25)) : 255 * smooth(0.72, 0.9, n.y) * (1 - smooth(4, 11, y));
                const double k1 = island ? 26 : 9, k2 = island ? 22 : 14;
                v.u = x * k1, v.v = z * k1, v.u2 = x * k2, v.v2 = z * k2;
                row[0].push_back(v);
            }
            if (!k) continue;
            for (int i = 0; i < around; i++) {
                const V &a = row[1][size_t(i)], &b = row[1][size_t(i + 1)], &c = row[0][size_t(i)], &d = row[0][size_t(i + 1)];
                auto three = [&](const V& p, const V& q, const V& r) {
                    if (at.mirrored && p.p.y <= 0 && q.p.y <= 0 && r.p.y <= 0) return;
                    if (island && std::max({std::fabs(p.p.x), std::fabs(q.p.x), std::fabs(r.p.x)}) < HALF_X && std::max({std::fabs(p.p.z), std::fabs(q.p.z), std::fabs(r.p.z)}) < HALF_Z) return;
                    P3 out = cross(q.p - p.p, r.p - p.p);
                    at.shape({p, q, r}, m, Painter::SOLID, out.y < 0 ? out * -1 : out);
                };
                if (k & 1) three(a, b, c), three(b, d, c);
                else three(a, d, c), three(a, b, d);
            }
        }
    }

    // Sand under the water, which is lost to sight as it gets deeper.
    void shallows() {
        Material m = of(tex.sand);
        m.blend = BLEND_ALPHA, m.depth_write = false, m.combine = COMBINE_MODULATE2;
        constexpr int AROUND = 24;
        auto corner = [&](int i, int k) {
            const P3 p = ring_at(k ? 15.6 : 13.1, TAU * (i + k * 0.5) / AROUND);
            V v{p, light(p, {0, 1, 0}, 1, fires) * 0.62, k ? 0.0 : 255.0, p.x * 22, p.z * 22};
            return v;
        };
        for (int i = 0; i < AROUND; i++) at.shape({corner(i, 0), corner(i + 1, 0), corner(i, 1)}, m, Painter::BLENDED), at.shape({corner(i + 1, 0), corner(i + 1, 1), corner(i, 1)}, m, Painter::BLENDED);
    }

    // One side of something of stone: a grid of light at its corners is enough of one square.
    void side(P3 p, P3 along, P3 down, P3 out, double w, double h, const Texture& t, double scale) {
        Material m = of(t);
        m.combine = COMBINE_MODULATE2;
        over(m, tex.detail, BLEND_SIGNED, 0, 2);
        std::vector<V> s;
        for (int i = 0; i < 4; i++) {
            double x = i == 1 || i == 2 ? w : 0, y = i > 1 ? h : 0;
            V v{p + along * x + down * y};
            v.c = light(v.p, out, dot(out, SUN) > 0 ? sunlight(v.p + out * 0.05) : 0, fires), v.u = x * scale, v.v = y * scale;
            s.push_back(v);
        }
        at.shape(s, m, Painter::SOLID, out);
    }
    void box(const Box& b, const Texture& t, double scale, bool top = true, bool bottom = false) {
        const P3 X{1, 0, 0}, Y{0, 1, 0}, Z{0, 0, 1}, l = b.low, h = b.high, d = h - l;
        side({l.x, h.y, l.z}, X, Y * -1, Z * -1, d.x, d.y, t, scale), side({l.x, h.y, h.z}, X, Y * -1, Z, d.x, d.y, t, scale);
        side({l.x, h.y, l.z}, Z, Y * -1, X * -1, d.z, d.y, t, scale), side({h.x, h.y, l.z}, Z, Y * -1, X, d.z, d.y, t, scale);
        if (top) side({l.x, h.y, l.z}, X, Z, Y, d.x, d.z, t, scale);
        if (bottom) side({l.x, l.y, l.z}, X, Z, Y * -1, d.x, d.z, t, scale);
    }
    // With a light map: part k of its texture.
    void lit_side(int k, const Texture& t, P3 out, int across, int along) {
        const Part& q = PARTS[k];
        Material m = of(t);
        m.combine = COMBINE_TEXTURE;
        over(m, tex.light, BLEND_MODULATE2, 1);
        auto corner = [&](int i, int j) {
            double x = q.w * i / across, y = q.h * j / along;
            V v{q.at + q.along * x + q.down * y};
            v.u = x * 32, v.v = y * 32, v.u2 = q.x + 0.5 + x * 8, v.v2 = q.y + 0.5 + y * 8;
            return v;
        };
        for (int j = 0; j < along; j++)
            for (int i = 0; i < across; i++) at.shape({corner(i, j), corner(i + 1, j), corner(i + 1, j + 1), corner(i, j + 1)}, m, Painter::SOLID, out);
    }

    void temple() {
        lit_side(0, tex.slabs, {0, 1, 0}, 2, 3);
        box({{-HALF_X, 1.2, -HALF_Z}, {HALF_X, FLOOR, HALF_Z}}, tex.blocks, 32, false);
        for (int i = 0; i < 2 && !at.mirrored; i++) box({{-2, 1.0, -HALF_Z - 0.45 * (i + 1)}, {2.4, FLOOR - 0.3 * (i + 1), -HALF_Z - 0.45 * i}}, tex.slabs, 32);
        lit_side(1, tex.blocks, {1, 0, 0}, 1, 1), lit_side(2, tex.blocks, {-1, 0, 0}, 1, 1);
        side({WALL.low.x, WALL.high.y, WALL.low.z}, {1, 0, 0}, {0, 0, 1}, {0, 1, 0}, 0.3, 2.4, tex.blocks, 32);
        for (const Box& b : BEAMS) box(b, tex.blocks, 32, true, true);

        Material m = of(tex.marble);
        m.combine = COMBINE_MODULATE2;
        over(m, tex.detail, BLEND_SIGNED, 0, 1);
        for (const Column& c : COLUMNS) {
            const int SIDES = far_off({c.x, 4, c.z}, 17) ? 5 : 8;
            auto corner = [&](int i, double y, double r) {
                double a = TAU * (i + 0.5) / SIDES;
                P3 n{std::cos(a), 0, std::sin(a)};
                V v{{c.x + r * n.x, y, c.z + r * n.z}};
                v.c = light(v.p, n, dot(n, SUN) > 0 ? sunlight(v.p + n * 0.1) : 0, fires), v.u = 128.0 * i / SIDES, v.v = (c.top - y) * 32;
                return v;
            };
            for (int i = 0; i < SIDES; i++) {
                double a = TAU * (i + 1) / SIDES;
                at.shape({corner(i, c.top, THICK * 0.86), corner(i + 1, c.top, THICK * 0.86), corner(i + 1, FLOOR, THICK), corner(i, FLOOR, THICK)}, m, Painter::SOLID, {std::cos(a), 0.02, std::sin(a)});
            }
            const bool simple = far_off({c.x, 4, c.z}, 17);
            if (!simple) box({{c.x - 0.5, FLOOR, c.z - 0.5}, {c.x + 0.5, FLOOR + 0.22, c.z + 0.5}}, tex.blocks, 32);
            if (c.top > 5 && simple) continue;
            if (c.top > 5) box({{c.x - 0.46, c.top - 0.24, c.z - 0.46}, {c.x + 0.46, c.top, c.z + 0.46}}, tex.blocks, 32, false, true);
            else {
                std::vector<V> top;
                for (int i = 0; i < SIDES; i++) {
                    V v = corner(i, c.top, THICK * 0.86);
                    v.u = v.p.x * 32, v.v = v.p.z * 32, v.c = light(v.p, {0, 1, 0}, 1, fires), top.push_back(v);
                }
                at.shape(top, m, Painter::SOLID, {0, 1, 0});
            }
        }
        if (at.mirrored) return;
        box({{RING.x - 0.5, FLOOR, RING.z - 0.5}, {RING.x + 0.5, 2.6, RING.z + 0.5}}, tex.blocks, 32);
        for (const P3& f : FIRES) box({{f.x - 0.22, 0.4, f.z - 0.22}, {f.x + 0.22, f.y - 0.35, f.z + 0.22}}, tex.blocks, 48);
    }

    // Gold that turns: the texture is lit, and the surroundings are added by where the eye's ray goes from there.
    void ring() {
        Material m = of(tex.gold);
        over(m, tex.mirror, BLEND_ADD, 1);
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
        for (int i = 0; i < LONG; i++)
            for (int j = 0; j < ROUND; j++) {
                auto [a, na] = corner(i, j);
                auto [b, nb] = corner(i + 1, j);
                auto [c, nc] = corner(i + 1, j + 1);
                auto [d, nd] = corner(i, j + 1);
                at.shape({a, b, c}, m, Painter::SOLID, cross_out(a, b, c, na + nb + nc)), at.shape({a, c, d}, m, Painter::SOLID, cross_out(a, c, d, na + nc + nd));
            }
    }
    static P3 cross_out(const V& a, const V& b, const V& c, P3 like) {
        P3 n = cross(b.p - a.p, c.p - a.p);
        return dot(n, like) < 0 ? n * -1 : n;
    }

    void banners() {
        Material m = of(tex.emblem);           // the emblem over the cloth's colour
        m.combine = COMBINE_DECAL, m.wrap_u = m.wrap_v = WRAP_CLAMP;
        over(m, tex.weave, BLEND_SIGNED, 1);
        for (int k = 0; k < 2; k++) {
            constexpr int ACROSS = 3, DOWN = 4;
            const double x0 = k ? 3.0 : -3.0;
            auto corner = [&](int i, int j) {
                const double s = double(i) / ACROSS, t = double(j) / DOWN, swing = t * (0.16 * std::sin(TAU * (6 * phase + 0.8 * s - 0.5 * t + 0.3 * k)) + 0.08 * wave(5, 0.7 * t));
                V v{{x0 + swing, 5.95 - 2.5 * t, 2.1 + 1.8 * s}};
                const double fold = 0.8 + 0.5 * std::cos(TAU * (6 * phase + 0.8 * s - 0.5 * t + 0.3 * k)) * (0.3 + 0.7 * t);
                v.c = (k ? P3{186, 44, 38} : P3{40, 66, 168}) * fold, v.u = 64 * s, v.v = 88 * t - 8, v.u2 = 160 * s, v.v2 = 220 * t;
                return v;
            };
            for (int j = 0; j < DOWN; j++)
                for (int i = 0; i < ACROSS; i++) at.shape({corner(i, j), corner(i + 1, j), corner(i + 1, j + 1)}, m, Painter::SOLID), at.shape({corner(i, j), corner(i + 1, j + 1), corner(i, j + 1)}, m, Painter::SOLID);
        }
    }

    struct Palm {
        double x, z, tall, lean, to;
    };
    static constexpr Palm PALMS[7] = {{9.3, -6.2, 5.6, 1.5, 5.6}, {10.6, 2.0, 6.4, 1.8, 0.4}, {7.6, 7.6, 5.2, 1.3, 1.1}, {2.6, 10.6, 6.2, 1.7, 1.7}, {-9.6, 4.6, 5.4, 1.6, 2.7}, {-8.8, -5.4, 6.6, 1.9, 3.9}, {-3.4, -10.6, 4.8, 1.5, 4.4}};
    void palms() {
        Material bark = of(tex.bark), leaf = of(tex.frond);
        bark.combine = COMBINE_SIGNED;
        leaf.alpha_ref = 110, leaf.combine = COMBINE_MODULATE2, leaf.wrap_u = leaf.wrap_v = WRAP_CLAMP;
        for (int n = 0; n < 7; n++) {
            const Palm& p = PALMS[n];
            // On the far side the island hides what the water would mirror.
            if (at.mirrored && std::hypot(p.x - at.eye.x, p.z - at.eye.z) > std::hypot(at.eye.x, at.eye.z) + 1) continue;
            const double foot = ground(p.x, p.z) - 0.15, blow = 0.12 * wave(3, 0.13 * n) + 0.05 * wave(7, 0.31 * n);
            auto middle = [&](double t) { return P3{p.x + (p.lean * t * t + blow * t * t) * std::cos(p.to), foot + p.tall * t, p.z + (p.lean * t * t + blow * t * t) * std::sin(p.to)}; };
            const bool simple = far_off({p.x, 3, p.z}, 13);
            const int SIDES = simple ? 3 : 5, UP = simple ? 2 : 4;
            auto corner = [&](int i, int j) {
                const double a = TAU * i / SIDES, t = double(j) / UP, r = 0.2 - 0.09 * t;
                P3 d{std::cos(a), 0, std::sin(a)};
                V v{middle(t) + d * r};
                v.c = light(v.p, d, 1, fires) * 0.9 + P3{26, 26, 18}, v.u = 32.0 * i / SIDES * 2, v.v = 256.0 * j / UP;
                return v;
            };
            for (int j = 0; j < UP; j++)
                for (int i = 0; i < SIDES; i++) {
                    double a = TAU * (i + 0.5) / SIDES;
                    at.shape({corner(i, j), corner(i + 1, j), corner(i + 1, j + 1)}, bark, Painter::SOLID, {std::cos(a), 0, std::sin(a)});
                    at.shape({corner(i, j), corner(i + 1, j + 1), corner(i, j + 1)}, bark, Painter::SOLID, {std::cos(a), 0, std::sin(a)});
                }
            const P3 top = middle(1);
            const int FRONDS = at.mirrored ? 7 : 8;
            const int PIECES = simple ? 2 : 3;
            for (int i = 0; i < FRONDS; i++) {
                const double a = TAU * (i + 0.3 * hash(n, i, 201)) / FRONDS, reach = 2.5 + 0.6 * hash(n, i, 202), lift = 0.5 + 0.6 * hash(n, i, 203), sway = 0.1 * wave(4, 0.1 * i + 0.2 * n);
                const P3 d{std::cos(a), 0, std::sin(a)}, wide{-d.z, 0, d.x};
                auto edge = [&](int k, int s) {
                    const double t = double(k) / PIECES;
                    V v{top + d * (reach * t) + P3{0, lift * 2 * t - (2.6 + sway) * t * t, 0} + wide * (s * 0.55 + sway * t) + P3{0, -0.12 * std::abs(s), 0}};
                    v.c = light(v.p, unit(P3{0, 1, 0} + d * (1.4 * t)), 1, fires) * (0.7 + 0.45 * t), v.u = 127 * t, v.v = 32 + 31.5 * s;
                    return v;
                };
                for (int k = 0; k < PIECES - 1; k++) at.shape({edge(k, -1), edge(k + 1, -1), edge(k + 1, 1)}, leaf, Painter::LEAF), at.shape({edge(k, -1), edge(k + 1, 1), edge(k, 1)}, leaf, Painter::LEAF);
                at.shape({edge(PIECES - 1, -1), edge(PIECES, 0), edge(PIECES - 1, 1)}, leaf, Painter::LEAF);
            }
        }
    }
    void ferns() {
        Material leaf = of(tex.fern);
        leaf.alpha_ref = 110, leaf.combine = COMBINE_MODULATE2, leaf.wrap_u = leaf.wrap_v = WRAP_CLAMP;
        for (int n = 0; n < 34; n++) {
            const double a = TAU * (n + 0.7 * hash(n, 0, 211)) / 34, r = 7.7 + 2.6 * hash(n, 1, 211), x = r * std::cos(a), z = r * std::sin(a), y = ground(x, z), big = 0.7 + 0.6 * hash(n, 2, 211);
            if (y < 0.7 || (std::fabs(x) < HALF_X + 0.3 && std::fabs(z) < HALF_Z + 1.4) || (std::fabs(x - 3) < 1.8 && z < -7)) continue;
            const P3 c = light({x, y + 0.5, z}, {0, 1, 0}, sunlight({x, y + 0.4, z}), fires), d = unit({at.right.x, 0, at.right.z});
            const double sway = 0.06 * wave(5, 0.17 * n);
            auto corner = [&](double s, double t, double u, double v) { return V{{x + d.x * (s * big * 0.7 + sway * t), y - 0.08 + big * t, z + d.z * (s * big * 0.7 + sway * t)}, c * (0.6 + 0.5 * t), 255, u, v}; };
            at.shape({corner(-1, 1, 0, 0), corner(1, 1, 64, 0), corner(1, 0, 64, 64), corner(-1, 0, 0, 64)}, leaf, Painter::LEAF);
        }
    }

    // What lies on the ground takes light away from it.
    void shadows() {
        Material m = of(tex.shadow);
        m.blend = BLEND_MODULATE, m.depth_write = false, m.depth_bias = -40, m.wrap_u = m.wrap_v = WRAP_CLAMP;
        for (const Palm& p : PALMS) {
            const double x0 = p.x - SUN.x * 0.9, z0 = p.z - SUN.z * 0.9, big = 1.7;
            auto corner = [&](int i, int j) {
                double x = x0 + big * (i - 1), z = z0 + big * (j - 1);
                return V{{x, ground(x, z) + 0.1, z}, {255, 255, 255}, 255, 16.0 * i, 16.0 * j};
            };
            for (int j = 0; j < 2; j++)
                for (int i = 0; i < 2; i++) at.shape({corner(i, j), corner(i + 1, j), corner(i + 1, j + 1)}, m, Painter::BLENDED), at.shape({corner(i, j), corner(i + 1, j + 1), corner(i, j + 1)}, m, Painter::BLENDED);
        }
    }

    void water() {
        Material m = of(tex.water);
        m.blend = BLEND_ALPHA, m.depth_write = false, m.combine = COMBINE_MODULATE2;
        over(m, tex.ripples, BLEND_ADD, 1);
        const double radii[7] = {12.6, 13.6, 15.2, 18, 23, 31, 43};
        constexpr int AROUND = 24;
        auto corner = [&](int i, int k) {
            const auto [x, y, z] = ring_at(radii[k], TAU * (i + (k & 1) * 0.5) / AROUND);
            V v{{x, 0, z}};
            // Shallow: the ground is seen. Seen from above: its own colour; at a flat angle: what it mirrors.
            const double deep = (k > 2 ? 1.0 : smooth(-0.05, 0.5, -y)), steep = at.eye.y / length(at.eye - v.p);
            v.a = 255 * deep * mix(0.34, 0.85, smooth(0.04, 0.5, steep));
            v.c = mix(P3{120, 112, 118}, P3{96, 124, 132}, smooth(0, 0.4, steep));
            v.u = x * 12 + 128 * phase, v.v = z * 12 + 128 * phase, v.u2 = x * 17 - 256 * phase, v.v2 = z * 17 + 128 * phase;
            return v;
        };
        for (int k = 0; k < 6; k++)
            for (int i = 0; i < AROUND; i++) {
                const V a = corner(i, k), b = corner(i + 1, k), c = corner(i, k + 1), d = corner(i + 1, k + 1);
                auto three = [&](const V& p, const V& q, const V& r) { if (p.a + q.a + r.a > 0) at.shape({p, q, r}, m, Painter::BLENDED); };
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

        Material flame = of(tex.flame), glow = of(tex.glow), smoke = of(tex.smoke), runes = of(tex.runes), gem, shaft;
        for (Material* m : {&flame, &glow, &runes, &shaft}) m->blend = BLEND_ADD, m->depth_write = false;
        for (Material* m : {&flame, &glow, &smoke}) m->wrap_u = m->wrap_v = WRAP_CLAMP;
        glow.combine = COMBINE_TEXTURE, runes.depth_bias = -6;
        smoke.blend = BLEND_ALPHA, smoke.depth_write = false, smoke.combine = COMBINE_MODULATE2;
        gem.blend = BLEND_ALPHA, gem.depth_write = false, gem.fog = shaft.fog = true;
        Material crystal = of(tex.detail);
        crystal.blend = BLEND_ALPHA, crystal.depth_write = false, crystal.combine = COMBINE_ADD;

        for (int f = 0; f < 2; f++) {
            const P3 p = FIRES[f];
            add(p, [=, this] {
                for (int i = 0; i < 3; i++) {
                    const double k = 0.8 + 0.25 * wave(17 + 6 * i, 0.3 * i + 0.4 * f), h = (1.15 - 0.22 * i) * k;
                    at.sprite(p + P3{0.07 * wave(11 + i, 0.4 * i), h / 2 - 0.42, 0}, 0.8 - 0.14 * i, h, {255, 230, 200}, 230, 64, 64, flame, 0.1 * wave(13 + 2 * i, 0.2 * f));
                }
                at.sprite(p, 2.6, 2.6, {}, 130 * fires[f], 32, 32, glow);
            });
            if (at.mirrored) continue;
            for (int i = 0; i < 6; i++) {
                double age = std::fmod(3 * phase + i / 6.0 + 0.4 * f, 1.0);
                const P3 q = p + P3{0.9 * age * age + 0.12 * std::sin(TAU * age + i), 0.5 + 3.4 * age, -0.5 * age * age};
                add(q, [=, this] { at.sprite(q, 0.5 + 1.7 * age, 0.5 + 1.7 * age, mix(P3{176, 116, 80}, P3{116, 110, 124}, smooth(0, 0.4, age)), 170 * smooth(0, 0.15, age) * (1 - age), 64, 64, smoke, i + 0.8 * age); });
            }
        }
        if (!at.mirrored) {
            add({-2.8, 4, -3}, [=, this] {           // signs on the wall that come and go one after the other
                for (int i = 0; i < 4; i++) {
                    auto bright = [&](int k) { return 90 + 160 * smooth(0.1, 1, 0.5 + 0.5 * wave(3, -0.16 * k)); };
                    const double z0 = -4.0 + 0.5 * i, u = 32.0 * i;
                    V a{{-2.84, 4.35, z0}, {255, 255, 255}, bright(i), u, 0}, b{{-2.84, 4.35, z0 + 0.5}, {255, 255, 255}, bright(i + 1), u + 32, 0}, c = b, d = a;
                    c.p.y = d.p.y = 3.85, c.v = d.v = 32;
                    at.shape({a, b, c, d}, runes, Painter::BLENDED, {1, 0, 0});
                }
            });
            for (int i = 0; i < 3; i++) {             // light that comes in between the columns: nothing at its rims and at its end
                const P3 from{-2.7, 5.9, -0.1 + 3 * i - 3 * (i == 2) + 0.6 * i}, d = SUN * -4.6;
                const P3 to = from + d;
                add(mix(from, to, 0.6), [=, this] {
                    const P3 w{0, 0, 0.62};
                    const double k = 84 + 16 * wave(2, 0.3 * i);
                    auto corner = [&](P3 p, double s, double a) { return V{p + w * s, {255, 190, 120}, a}; };
                    for (int s = -1; s <= 1; s += 2) at.shape({corner(from, 0, k), corner(from, s, 0), corner(to, s * 1.3, 0), corner(to, 0, k * 0.15)}, shaft, Painter::BLENDED);
                });
            }
            for (int i = 0; i < 18; i++) {            // fireflies
                const double a = TAU * hash(i, 0, 221) + 0.5 * wave(1 + i % 2, hash(i, 1, 221)), r = 4.4 + 7 * hash(i, 2, 221), x = r * std::cos(a), z = r * std::sin(a);
                const P3 p{x, std::max(ground(x, z), 0.0) + 0.5 + 1.8 * hash(i, 3, 221) + 0.3 * wave(3, hash(i, 4, 221)), z};
                add(p, [=, this] { at.sprite(p, 0.26, 0.26, {}, 130 + 120 * wave(5 + i % 5, hash(i, 5, 221)), 32, 32, glow); });
            }
        }
        for (int i = 0; i < 5 && !at.mirrored; i++) { // crystals round the ring
            const double a = TAU * (phase + i / 5.0), turn = TAU * 3 * phase + i;
            const P3 p{RING.x + 1.05 * std::cos(a), RING.y - 0.75 + 0.14 * wave(3, 0.2 * i), RING.z + 1.05 * std::sin(a)};
            add(p, [=, this] {
                const P3 tip[2] = {{0, 0.3, 0}, {0, -0.3, 0}};
                for (int up = 0; up < 2; up++)
                    for (int s = 0; s < 4; s++) {
                        auto rim = [&](int k) { return P3{0.14 * std::cos(turn + PI / 2 * k), 0, 0.14 * std::sin(turn + PI / 2 * k)}; };
                        const P3 e[3] = {tip[up], rim(s), rim(s + 1)};
                        const P3 n = unit(e[0] * 0.5 + e[1] + e[2]), look = unit(p - at.seen_from());
                        const double shine = std::pow(std::max(0.0, -dot(look - n * (2 * dot(look, n)), SUN * -1)), 6);
                        const P3 c = P3{-40, 34, 70} + P3{60, 60, 50} * std::max(0.0, dot(n, SUN)) + P3{190, 170, 140} * shine;
                        std::vector<V> f;
                        for (int k = 0; k < 3; k++) f.push_back({p + e[k], c, k ? 190.0 : 240.0, 20.0 * k, 30.0 * (k & 1)});
                        at.shape(f, crystal, Painter::BLENDED, n);
                    }
            });
        }
        std::stable_sort(things.begin(), things.end(), [](const Thing& a, const Thing& b) { return a.away > b.away; });
        for (const Thing& t : things) t.draw();
    }
};

}  // namespace

std::vector<Record> scene_lagoon(unsigned seed, World& world) {
    static World kept;
    static const Textures tex = make_textures(kept);
    world.mem = kept.mem;
    world.background = rgb565(120, 92, 110), world.fog_colour = rgb565(158, 112, 116);
    for (int i = 0; i < 64; i++) {
        const double depth = i / 64.0, w = NEAR * FAR / (FAR - depth * (FAR - NEAR));      // how far away such a depth is
        world.fog[size_t(i)] = uint8_t(std::lround(170 * smooth(14, 90, w)));
    }

    Painter paint;
    paint.without = int(seed / 1000);
    const double t = (seed % 1000 % FRAMES) / 60.0;
    auto [eye, to] = camera(t);
    auto way = [](double s) { auto [e, a] = camera(s); return unit(P3{a.x - e.x, 0, a.z - e.z}); };
    const P3 w0 = way(t - 0.15), w1 = way(t + 0.15);
    const double roll = std::clamp(0.22 * (w0.x * w1.z - w0.z * w1.x) / 0.3, -0.12, 0.12);      // into the bend
    paint.eye = eye, paint.ahead = unit(to - eye);
    const P3 flat = unit(cross({0, 1, 0}, paint.ahead)), above = cross(paint.ahead, flat);
    paint.right = flat * std::cos(roll) + above * std::sin(roll), paint.up = above * std::cos(roll) - flat * std::sin(roll);

    Lagoon scene{paint, tex, t / SECONDS, {}};
    for (int f = 0; f < 2; f++) scene.fires[f] = 0.85 + 0.12 * scene.wave(19, 0.3 * f) + 0.1 * scene.wave(31, 0.7 * f) + 0.06 * scene.wave(47);

    const std::array<double, 7> island{3.7, 5.8, 7.8, 9.4, 10.8, 12.0, 13.1};
    const std::array<double, 4> hills{38, 45, 54, 66};
    for (bool mirrored : {true, false}) {
        if (mirrored && paint.without == 6) continue;
        paint.mirrored = mirrored;
        scene.sky(), scene.land(hills, 22, false), scene.land(island, 24, true);
        scene.temple(), scene.palms();
        if (!mirrored) scene.ring(), scene.banners(), scene.ferns();
        // Translucent ones, in the order they are drawn: what is mirrored, the water over it, what is above the water.
        scene.sun();
        if (!mirrored) scene.shadows(), scene.shallows(), scene.water();
        scene.air();
    }
    std::vector<Record> all = std::move(paint.solid);
    all.insert(all.end(), paint.leaves.begin(), paint.leaves.end());
    all.insert(all.end(), paint.blended.begin(), paint.blended.end());
    return all;
}

}  // namespace pvr
