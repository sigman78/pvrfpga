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

std::vector<Record> scene_random(unsigned seed) { return random_triangles(seed, 1500, 60); }
std::vector<Record> scene_small(unsigned seed) { return random_triangles(seed, 4000, 12); }
std::vector<Record> scene_large(unsigned seed) { return random_triangles(seed, 300, 300); }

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

std::vector<Record> scene_sheet(unsigned seed) {
    Rng rng(seed);
    return sheet(rng, 20, 0.2, 0.8);
}

// Four such layers through each other: every pixel is covered four times.
std::vector<Record> scene_layers(unsigned seed) {
    Rng rng(seed);
    std::vector<Record> pb;
    for (int cell : {80, 40, 32, 20}) pb = sheet(rng, cell, 0.1, 0.9, std::move(pb));
    return pb;
}

// Boxes standing on a floor, seen in perspective from above the floor's near
// end. Each side is lit by where it faces. Sides facing away are left out, as
// the host would.
std::vector<Record> scene_boxes(unsigned seed) {
    Rng rng(seed);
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
        return true;
    };
    auto quad = [&](V a, V b, V c, V d, int r, int g, int bl) {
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
        double turn = (p[1].x - p[0].x) * (p[2].y - p[0].y) - (p[2].x - p[0].x) * (p[1].y - p[0].y);
        if (turn <= 0) return;
        submit(pb, p[0], p[1], p[2]);
        submit(pb, p[0], p[2], p[3]);
    };

    // The floor, in squares of two colours.
    for (int j = 0; j < 30; j++) {
        for (int i = -16; i < 16; i++) {
            double x = i * 3.0, z = j * 3.0;
            int shade = ((i + j) & 1) ? 90 : 130;
            quad({x, 0, z + 3}, {x + 3, 0, z + 3}, {x + 3, 0, z}, {x, 0, z}, shade, shade, shade + 30);
        }
    }
    // The boxes.
    for (int n = 0; n < 220; n++) {
        double w = uniform(rng, 0.6, 2.2), h = uniform(rng, 0.8, 7.0), d = uniform(rng, 0.6, 2.2);
        double x = uniform(rng, -40, 40), z = uniform(rng, 2, 85);
        int r = 80 + rng() % 176, g = 80 + rng() % 176, b = 80 + rng() % 176;
        auto lit = [&](double f, V a, V bb, V c, V dd) { quad(a, bb, c, dd, int(r * f), int(g * f), int(b * f)); };
        V p000 = {x, 0, z}, p100 = {x + w, 0, z}, p010 = {x, h, z}, p110 = {x + w, h, z};
        V p001 = {x, 0, z + d}, p101 = {x + w, 0, z + d}, p011 = {x, h, z + d}, p111 = {x + w, h, z + d};
        lit(0.75, p010, p110, p100, p000);   // front
        lit(0.45, p111, p011, p001, p101);   // back
        lit(0.60, p011, p010, p000, p001);   // left
        lit(0.60, p110, p111, p101, p100);   // right
        lit(1.00, p011, p111, p110, p010);   // top
    }
    return pb;
}

}  // namespace

const std::vector<Scene>& scenes() {
    static const std::vector<Scene> all = {
        {"boxes", "220 boxes on a floor in perspective, far sides left out", scene_boxes},
        {"random", "1,500 triangles up to 120 pixels across, anywhere", scene_random},
        {"small", "4,000 triangles up to 24 pixels across", scene_small},
        {"large", "300 triangles up to 600 pixels across", scene_large},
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
