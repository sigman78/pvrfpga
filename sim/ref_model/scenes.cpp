#include "scenes.hpp"

#include <algorithm>
#include <cmath>
#include <random>

#include "setup.hpp"

namespace pvr {

namespace {

using Rng = std::mt19937;

double uniform(Rng& rng, double lo, double hi) { return lo + (hi - lo) * (rng() / 4294967296.0); }

uint16_t any_colour(Rng& rng) { return rgb565(64 + rng() % 192, 64 + rng() % 192, 64 + rng() % 192); }

// Triangles of every size, anywhere, some hanging over the screen's sides.
std::vector<Record> random_triangles(unsigned seed, int count, double size) {
    Rng rng(seed);
    std::vector<Record> pb;
    for (int i = 0; i < count; i++) {
        double cx = uniform(rng, -40, SCREEN_W + 40), cy = uniform(rng, -40, SCREEN_H + 40);
        Point p[3];
        for (auto& q : p)
            q = {cx + uniform(rng, -size, size), cy + uniform(rng, -size, size), uniform(rng, 0, 1),
                 uniform(rng, 0, 255), uniform(rng, 0, 255), uniform(rng, 0, 255)};
        submit(pb, p[0], p[1], p[2]);
    }
    return pb;
}

std::vector<Record> scene_random(unsigned seed, World&) { return random_triangles(seed, 1500, 60); }
std::vector<Record> scene_small(unsigned seed, World&) { return random_triangles(seed, 4000, 12); }
std::vector<Record> scene_large(unsigned seed, World&) { return random_triangles(seed, 300, 300); }

// One layer over the whole screen: a grid of squares with every inner corner
// moved a little, each square cut in two. Every pixel is in exactly one
// triangle.
std::vector<Record> sheet(Rng& rng, int cell, double z_near, double z_far, std::vector<Record> pb = {}) {
    int nx = SCREEN_W / cell, ny = SCREEN_H / cell;
    std::vector<Point> grid((nx + 1) * (ny + 1));
    for (int j = 0; j <= ny; j++) {
        for (int i = 0; i <= nx; i++) {
            bool inner = i > 0 && i < nx && j > 0 && j < ny;
            // Less than a quarter of a square, or a square could fold over the
            // line it is cut along and its two halves overlap.
            double jitter = inner ? cell * 0.2 : 0;
            // Sixteenths exactly, so that rounding moves no corner.
            double x = std::round((i * cell + uniform(rng, -jitter, jitter)) * 16) / 16;
            double y = std::round((j * cell + uniform(rng, -jitter, jitter)) * 16) / 16;
            grid[j * (nx + 1) + i] = {x, y, uniform(rng, z_near, z_far)};
        }
    }
    for (int j = 0; j < ny; j++) {
        for (int i = 0; i < nx; i++) {
            Point a = grid[j * (nx + 1) + i], b = grid[j * (nx + 1) + i + 1];
            Point c = grid[(j + 1) * (nx + 1) + i], d = grid[(j + 1) * (nx + 1) + i + 1];
            if (rng() & 1) {
                submit(pb, a, b, c, any_colour(rng));
                submit(pb, b, d, c, any_colour(rng));
            } else {
                submit(pb, a, b, d, any_colour(rng));
                submit(pb, a, d, c, any_colour(rng));
            }
        }
    }
    return pb;
}

// Two triangles over the whole screen, of one colour that the seed chooses.
// Two of these after each other look alike to everything but the colour.
std::vector<Record> scene_plain(unsigned seed, World&) {
    std::vector<Record> pb;
    uint16_t colour = rgb565(int(seed * 97 % 256), int(seed * 181 % 256), int(seed * 53 % 256));
    submit(pb, {0, 0, 0.5}, {SCREEN_W, 0, 0.5}, {SCREEN_W, SCREEN_H, 0.5}, colour, false);
    submit(pb, {0, 0, 0.5}, {SCREEN_W, SCREEN_H, 0.5}, {0, SCREEN_H, 0.5}, colour, false);
    return pb;
}

std::vector<Record> scene_sheet(unsigned seed, World&) {
    Rng rng(seed);
    return sheet(rng, 20, 0.2, 0.8);
}

// Four such layers through each other: every pixel is covered four times.
std::vector<Record> scene_layers(unsigned seed, World&) {
    Rng rng(seed);
    std::vector<Record> pb;
    for (int cell : {80, 40, 32, 20}) pb = sheet(rng, cell, 0.1, 0.9, std::move(pb));
    return pb;
}

// (scene_boxes and scene_town are below.) Boxes standing on a floor, seen in perspective from above the floor's near
// end. Each side is lit by where it faces. Sides facing away are left out, as
// the host would.
// Texels made up from their place: floor tiles with a seam, bricks, a band.
int speck(int u, int v, int k) { return int((unsigned(u) * 73856093u ^ unsigned(v) * 19349663u ^ unsigned(k) * 83492791u) >> 7) % 24; }
uint16_t floor_texel(int u, int v) {
    bool seam = u % 32 < 2 || v % 32 < 2;
    bool dark = ((u / 32) ^ (v / 32)) & 1;
    int c = seam ? 60 : (dark ? 120 : 190) + speck(u, v, 1);
    return rgb565(c, c, std::min(c + 25, 255));
}
uint16_t brick_texel(int u, int v) {
    int row = v / 8, shift = (row & 1) * 8;
    bool mortar = v % 8 == 0 || (u + shift) % 16 == 0;
    int c = mortar ? 215 : 150 + speck(u / 2, v / 2, row);
    return mortar ? rgb565(c, c, c) : rgb565(c + 60, c, c - 40);
}
uint16_t band_texel(int u, int v) {
    bool on = ((u / 8) & 1) ^ (v >= 4 && v < 12);
    return on ? rgb565(250, 220, 90) : rgb565(70, 60, 110);
}

std::vector<Record> boxes(unsigned seed, World& world, bool textured) {
    Rng rng(seed);
    Material floor_look, wall_look, band_look, plain;
    if (textured) {
        floor_look.texture = wall_look.texture = band_look.texture = true;
        floor_look.tex = add_texture(world, 6, 6, true, floor_texel);
        wall_look.tex = add_texture(world, 5, 5, true, brick_texel);
        band_look.tex = add_texture(world, 7, 4, true, band_texel);   // 128 x 16
        // Fog: none over the near nine tenths of the depth's range (depth is
        // crowded towards the far end), then more and more.
        for (int i = 0; i < 64; i++) world.fog[size_t(i)] = uint8_t(std::clamp((i - 57) * 40, 0, 255));
        world.fog_colour = world.background = rgb565(150, 170, 200);
        for (Material* m : {&floor_look, &wall_look, &band_look, &plain}) m->fog = true;
        floor_look.mip_bias = -1;   // sharper: a floor is seen at a flat angle
    }
    std::vector<Record> pb;
    struct V {
        double x, y, z;
    };
    const double near = 1.0, far = 120.0, focal = 560.0;
    const V eye = {0, 7, -6};
    const double pitch = 0.28;   // looking down a little

    auto project = [&](V w, Point& out) {
        double x = w.x - eye.x, y = w.y - eye.y, z = w.z - eye.z;
        double yc = y * std::cos(pitch) + z * std::sin(pitch);
        double zc = -y * std::sin(pitch) + z * std::cos(pitch);
        if (zc < near) return false;
        out = {SCREEN_W / 2 + focal * x / zc, SCREEN_H / 2 - focal * yc / zc, far * (zc - near) / (zc * (far - near))};
        out.w = zc;
        return true;
    };
    // `look` and, for a texture, its place at a and how far it goes to b
    // (across) and to d (down), in texels.
    auto quad = [&](V a, V b, V c, V d, int r, int g, int bl, const Material& look = {}, double u0 = 0, double v0 = 0,
                    double du = 0, double dv = 0) {
        // Seen from its front, a b c d go round clockwise on the screen.
        Point p[4];
        if (!project(a, p[0]) || !project(b, p[1]) || !project(c, p[2]) || !project(d, p[3])) return;
        // A colour per corner: the floor fades with distance, a box gets
        // darker towards its foot.
        const V w[4] = {a, b, c, d};
        for (int i = 0; i < 4; i++) {
            double f = w[i].y > 0 || a.y != d.y || a.y != b.y ? 0.55 + 0.45 * std::min(1.0, w[i].y / 4.0)
                                                              : 1.0 - 0.7 * std::min(1.0, w[i].z / 90.0);
            p[i].r = r * f, p[i].g = g * f, p[i].b = bl * f;
        }
        p[0].u = u0, p[0].v = v0;
        p[1].u = u0 + du, p[1].v = v0;
        p[2].u = u0 + du, p[2].v = v0 + dv;
        p[3].u = u0, p[3].v = v0 + dv;
        double turn = (p[1].x - p[0].x) * (p[2].y - p[0].y) - (p[2].x - p[0].x) * (p[1].y - p[0].y);
        if (turn <= 0) return;
        submit(pb, p[0], p[1], p[2], false, look);
        submit(pb, p[0], p[2], p[3], false, look);
    };

    // The floor, in squares of two colours.
    for (int j = 0; j < 30; j++) {
        for (int i = -16; i < 16; i++) {
            double x = i * 3.0, z = j * 3.0;
            int shade = ((i + j) & 1) ? 90 : 130;
            if (textured) quad({x, 0, z + 3}, {x + 3, 0, z + 3}, {x + 3, 0, z}, {x, 0, z}, 255, 255, 255, floor_look, 0, 0, 64, 64);
            else quad({x, 0, z + 3}, {x + 3, 0, z + 3}, {x + 3, 0, z}, {x, 0, z}, shade, shade, shade + 30);
        }
    }
    // The boxes.
    for (int n = 0; n < 220; n++) {
        double w = uniform(rng, 0.6, 2.2), h = uniform(rng, 0.8, 7.0), d = uniform(rng, 0.6, 2.2);
        double x = uniform(rng, -40, 40), z = uniform(rng, 2, 85);
        int r = 80 + rng() % 176, g = 80 + rng() % 176, b = 80 + rng() % 176;
        // Walls show bricks, 16 texels to a unit of length; every fourth box
        // has the band round it instead; tops are plain.
        const Material& wall = !textured ? plain : n % 4 == 0 ? band_look : wall_look;
        auto lit = [&](double f, V a, V bb, V c, V dd, bool top = false) {
            double across = std::hypot(bb.x - a.x, bb.z - a.z) * 16, down = (a.y - dd.y) * 16;
            if (textured && !top) quad(a, bb, c, dd, int(155 + 100 * f), int(155 + 100 * f), int(155 + 100 * f), wall, 0, 0, across, down);
            else quad(a, bb, c, dd, int(r * f), int(g * f), int(b * f), plain);
        };
        V p000 = {x, 0, z}, p100 = {x + w, 0, z}, p010 = {x, h, z}, p110 = {x + w, h, z};
        V p001 = {x, 0, z + d}, p101 = {x + w, 0, z + d}, p011 = {x, h, z + d}, p111 = {x + w, h, z + d};
        lit(0.75, p010, p110, p100, p000);   // front
        lit(0.45, p111, p011, p001, p101);   // back
        lit(0.60, p011, p010, p000, p001);   // left
        lit(0.60, p110, p111, p101, p100);   // right
        lit(1.00, p011, p111, p110, p010, true);   // top
    }
    return pb;
}

std::vector<Record> scene_boxes(unsigned seed, World& world) { return boxes(seed, world, false); }
std::vector<Record> scene_town(unsigned seed, World& world) { return boxes(seed, world, true); }

}  // namespace

const std::vector<Scene>& scenes() {
    static const std::vector<Scene> all = {
        {"boxes", "220 boxes on a floor in perspective, far sides left out", scene_boxes},
        {"town", "the same with textures in perspective, filtered, from their smaller copies; fog; dithering", scene_town},
        {"random", "1,500 triangles up to 120 pixels across, anywhere", scene_random},
        {"small", "4,000 triangles up to 24 pixels across", scene_small},
        {"large", "300 triangles up to 600 pixels across", scene_large},
        {"plain", "two triangles of one colour over the whole screen", scene_plain},
        {"sheet", "one layer of triangles over the whole screen, every pixel once", scene_sheet},
        {"layers", "four such layers through each other", scene_layers},
    };
    return all;
}

const Scene* find_scene(const std::string& name) {
    for (const Scene& s : scenes())
        if (s.name == name) return &s;
    return nullptr;
}

}  // namespace pvr
