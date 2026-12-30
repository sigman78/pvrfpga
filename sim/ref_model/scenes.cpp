#include "scenes.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <random>

#include "setup.hpp"

namespace pvr {

std::vector<Record> scene_halls(unsigned seed, World& world);     // halls.cpp
std::vector<Record> scene_stroll(unsigned seed, World& world);    // stroll.cpp
std::vector<Record> scene_lagoon(unsigned seed, World& world);    // lagoon.cpp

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
        Vertex p[3];
        for (auto& q : p)
            q = {cx + uniform(rng, -size, size), cy + uniform(rng, -size, size), uniform(rng, 0, 1),
                 uniform(rng, 0, 255), uniform(rng, 0, 255), uniform(rng, 0, 255)};
        submit(pb, p[0], p[1], p[2]);
    }
    return pb;
}

std::vector<Record> scene_random(unsigned seed, World&) { return random_triangles(seed, 1500, 60); }

// One surface of 45 x 45 squares over a part of the screen, a colour and a depth at each of its 2,116
// vertices: 4,050 triangles that share their vertices, as a mesh does. Inner vertices are moved by up to
// `jx`, `jy` pixels.
std::vector<Record> mesh_over(unsigned seed, double left, double top, double width, double height, double jx, double jy) {
    Rng rng(seed);
    const int n = 45;
    std::vector<Vertex> grid(size_t((n + 1) * (n + 1)));
    for (int j = 0; j <= n; j++) {
        for (int i = 0; i <= n; i++) {
            bool inner = i > 0 && i < n && j > 0 && j < n;
            double cx = left + i * width / n, cy = top + j * height / n;
            double x = std::round((cx + (inner ? uniform(rng, -jx, jx) : 0)) * 16) / 16;
            double y = std::round((cy + (inner ? uniform(rng, -jy, jy) : 0)) * 16) / 16;
            double z = 0.5 + 0.35 * std::sin(i * 0.31 + seed) * std::cos(j * 0.23) + uniform(rng, -0.05, 0.05);
            grid[size_t(j * (n + 1) + i)] = {x, y, z, uniform(rng, 30, 255), uniform(rng, 30, 255), uniform(rng, 30, 255)};
        }
    }
    std::vector<Record> pb;
    for (int j = 0; j < n; j++) {
        for (int i = 0; i < n; i++) {
            Vertex a = grid[size_t(j * (n + 1) + i)], b = grid[size_t(j * (n + 1) + i + 1)];
            Vertex c = grid[size_t((j + 1) * (n + 1) + i)], d = grid[size_t((j + 1) * (n + 1) + i + 1)];
            if ((i + j) & 1) submit(pb, a, b, c), submit(pb, b, d, c);
            else submit(pb, a, b, d), submit(pb, a, d, c);
        }
    }
    return pb;
}
// Over the screen, and nothing of it outside.
std::vector<Record> scene_mesh(unsigned seed, World&) { return mesh_over(seed, 4, 4, SCREEN_W - 8.0, SCREEN_H - 8.0, 2.5, 2); }
// The same mesh on 150 x 150 pixels: a triangle is a pixel or two across, and a row of pixels meets a new one
// at almost every step.
std::vector<Record> scene_fine(unsigned seed, World&) { return mesh_over(seed, 245, 165, 150, 150, 0.6, 0.6); }
uint16_t brick_texel(int x, int y);
uint16_t floor_texel(int u, int v);

// 48 squares of one texture that overlap their neighbours, each with a material of its own: the MIP level's
// bias goes up from square to square, every second one is in fog, every third is drawn without depth test
// and every fourth without depth write. (A triangle's material is a number of 8 bits; the other scenes have
// fewer than 16.)
std::vector<Record> scene_looks(unsigned, World& world) {
    Material base;
    base.texture = base.filter = base.mip = base.trilinear = true;
    base.tex = add_texture(world, 6, 6, true, brick_texel);
    std::vector<Record> pb;
    for (int i = 0; i < 48; i++) {
        Material m = base;
        m.mip_bias = -1 + i / 16.0;
        m.fog = i & 1;
        m.depth_func = i % 3 != 2 ? DEPTH_LESS : DEPTH_ALWAYS;
        m.depth_write = i % 4 != 3;
        double x = 80.0 * (i % 8) - 10, y = 80.0 * (i / 8) - 10, z = 0.2 + 0.01 * ((i * 7) % 48), size = 100, far = 278;
        Vertex a{x, y, z, 255, 255, 255, 0, 0}, b{x + size, y, z, 255, 230, 200, far, 0};
        Vertex c{x + size, y + size, z, 200, 230, 255, far, far}, d{x, y + size, z, 255, 255, 255, 0, far};
        submit(pb, a, b, c, false, m);
        submit(pb, a, c, d, false, m);
    }
    return pb;
}
// For the walk by blocks (docs/design.md, "The walk by blocks"), what the other scenes do not have. A near layer over the
// whole screen, and the same layer again at the same depth (not nearer: left out block by block). Then
// triangles without depth test that write a farther depth over parts of it, some of them thinner than a pixel
// with depths from one end of the range to the other. Then a layer in between, which has to win exactly
// where those wrote something farther: a block's word has to have gone up with them.
std::vector<Record> scene_blocks(unsigned seed, World&) {
    Rng rng(seed);
    std::vector<Record> pb;
    auto layer = [&](double z, int r, int g, int b) {
        submit(pb, {0, 0, z, double(r), double(g), double(b)}, {SCREEN_W, 0, z, double(r), double(g), double(b)},
               {SCREEN_W, SCREEN_H, z, double(r), 255, double(b)});
        submit(pb, {0, 0, z, double(r), double(g), double(b)}, {SCREEN_W, SCREEN_H, z, double(r), 255, double(b)},
               {0, SCREEN_H, z, double(r), double(g), double(b)});
    };
    layer(0.2, 40, 60, 200);
    layer(0.2, 250, 0, 0);
    Material over;
    over.depth_func = DEPTH_ALWAYS;
    for (int i = 0; i < 60; i++) {
        double cx = uniform(rng, 0, SCREEN_W), cy = uniform(rng, 0, SCREEN_H), size = uniform(rng, 6, 50);
        double z = uniform(rng, 0.6, 0.95);
        submit(pb, {cx, cy - size, z, 250, 220, 40}, {cx + size, cy + size, z, 250, 120, 40}, {cx - size, cy + size, z, 200, 60, 40},
               false, over);
    }
    for (int i = 0; i < 400; i++) {
        double x = uniform(rng, 0, SCREEN_W - 80), y = uniform(rng, 0, SCREEN_H - 80);
        double dx = uniform(rng, 10, 70), dy = uniform(rng, 10, 70), thin = uniform(rng, 0.1, 0.9);
        submit(pb, {x, y, uniform(rng, 0.05, 0.95), 255, 255, 255}, {x + dx, y + dy, uniform(rng, 0.05, 0.95), 0, 255, 0},
               {x + dx + thin, y + dy - thin, uniform(rng, 0.05, 0.95), 0, 0, 0}, false, over);
    }
    layer(0.5, 0, 160, 60);
    return pb;
}

// The depth functions and the depth bias (docs/gpu-spec.md, DEP-5 and RAS-13).
// On the left a wall that goes away from the eye, with posters in its plane but with other vertices:
// nearer by a bias they are seen whole, farther by one they are not seen at all.
// On the right six panels, each with something drawn over it at the same depth or beside it; what has to be
// seen there is in test.cpp, test_modes(). Below, 300 triangles at one of four depths, so that many
// pixels meet an equal depth, with any depth function, bias and depth write.
std::vector<Record> scene_decals(unsigned seed, World&) {
    Rng rng(seed);
    std::vector<Record> pb;
    auto wall_z = [](double x, double y) { return 0.2 + 0.002 * x + 0.0004 * y; };
    auto on_wall = [&](double x0, double y0, double x1, double y1, int r, int g, int b, const Material& m) {
        auto at = [&](double x, double y) { return Vertex{x, y, wall_z(x, y), double(r), double(g), double(b)}; };
        submit(pb, at(x0, y0), at(x1, y0 + 3), at(x1 - 2, y1), false, m);
        submit(pb, at(x0, y0), at(x1 - 2, y1), at(x0 + 4, y1 - 5), false, m);
    };
    auto panel = [&](double x0, double y0, double size, double z, int r, int g, int b, const Material& m = {}) {
        Vertex a{x0, y0, z, double(r), double(g), double(b)}, c = a, d = a, e = a;
        c.x += size, d.x += size, d.y += size, e.y += size;
        submit(pb, a, c, d, false, m);
        submit(pb, a, d, e, false, m);
    };
    auto with = [](int func, int bias = 0) {
        Material m;
        m.depth_func = func, m.depth_bias = bias;
        return m;
    };
    on_wall(8, 8, 300, 300, 120, 120, 130, {});
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++)
            on_wall(20 + 90 * i, 20 + 88 * j, 90 + 90 * i, 90 + 88 * j, 250, 90 * i, 100 * j, with(DEPTH_LESS, j == 2 && i == 1 ? 40 : -40));

    const int size = 96;
    auto place = [&](int n, auto&& draw) { draw(330.0 + 100 * (n % 3), 8.0 + 100 * (n / 3)); };
    // 0: the same again with "nearer or equal": seen.
    place(0, [&](double x, double y) { panel(x, y, size, 0.5, 200, 0, 0), panel(x, y, size, 0.5, 0, 200, 0, with(DEPTH_LEQUAL)); });
    // 1: the same again with "only equal": seen.
    place(1, [&](double x, double y) { panel(x, y, size, 0.5, 200, 0, 0), panel(x, y, size, 0.5, 0, 200, 0, with(DEPTH_EQUAL)); });
    // 2: nearer, with "only equal": not seen, and it must not hide what comes after it from farther off.
    place(2, [&](double x, double y) {
        panel(x, y, size, 0.5, 200, 0, 0), panel(x, y, size, 0.3, 0, 0, 200, with(DEPTH_EQUAL)), panel(x, y, size, 0.4, 0, 200, 0);
    });
    // 3: farther, with "nearer or equal": not seen.
    place(3, [&](double x, double y) { panel(x, y, size, 0.5, 0, 200, 0), panel(x, y, size, 0.50002, 200, 0, 0, with(DEPTH_LEQUAL)); });
    // 4: a bias beyond the near end stops there: two of them are at one depth, and the first stays.
    place(4, [&](double x, double y) {
        panel(x, y, size, 0.30, 0, 200, 0, with(DEPTH_LESS, -32768)), panel(x, y, size, 0.01, 200, 0, 0, with(DEPTH_LESS, -32768));
    });
    // 5: a bias beyond the far end stops there: still before the background.
    place(5, [&](double x, double y) { panel(x, y, size, 0.9, 0, 200, 0, with(DEPTH_LESS, 32767)); });

    for (int i = 0; i < 300; i++) {
        double x = uniform(rng, 0, SCREEN_W), y = uniform(rng, 400, SCREEN_H), big = uniform(rng, 8, 90), z = 0.3 + 0.1 * int(rng() % 4);
        Material m = with(int(rng() % 4), rng() % 4 ? 0 : int(rng() % 20001) - 10000);
        m.depth_write = rng() % 4 != 0;
        double r = rng() % 256, g = rng() % 256, b = rng() % 256;
        submit(pb, {x, y - big, z, r, g, b}, {x + big, y + big, z, g, b, r}, {x - big, y + big, z, b, r, g}, false, m);
    }
    return pb;
}

// What decides a pixel's MIP level: 36 strips that go away from the eye, from texels larger than a pixel to texels far
// smaller. Across: square textures, wide ones and tall ones, each with MIP levels and without. Down: the nearest level or two of them, with
// the material's MIP switch on and off; then fixed levels, 0 to 5 from left to right. (A texture without levels may have the switch on: it is drawn from what it has.)
std::vector<Record> scene_levels(unsigned, World& world) {
    auto paint = [](int u, int v) {
        bool check = ((u >> 2) ^ (v >> 2)) & 1;
        return rgb565(check ? 240 : 30, 40 + (u * 5 & 127), 60 + (v * 7 & 127));
    };
    std::vector<Texture> kinds;
    for (bool levels : {true, false})
        for (auto [nu, nv] : {std::pair{6, 6}, std::pair{6, 3}, std::pair{3, 6}}) kinds.push_back(add_texture(world, nu, nv, levels, paint));
    std::vector<Record> pb;
    for (int row = 0; row < 6; row++) {
        for (int k = 0; k < 6; k++) {
            Material m;
            m.texture = true, m.tex = kinds[size_t(k)], m.mip = row < 2, m.trilinear = row & 1, m.filter = true;
            if (row > 3) m.level = k, m.tex = kinds[size_t(row == 4 ? 0 : k % 3)];
            double x = 6 + 106 * k, y = 5 + 79 * row, w = 98, h = 74, far = 12;
            auto at = [&](double cx, double cy, double z, double u, double v, double away) {
                return Vertex{x + cx * w, y + cy * h, z, 255, 255, 255, u, v, away};
            };
            Vertex a = at(0.3, 0, 0.8, 0, 700, far), b = at(0.7, 0, 0.8, 200, 700, far), c = at(1, 1, 0.3, 60, 0, 1), d = at(0, 1, 0.3, 0, 0, 1);
            submit(pb, a, b, c, false, m);
            submit(pb, a, c, d, false, m);
        }
    }
    return pb;
}

// Beyond a texture's sides (TEX-16): every pair of ways across and down, for a texture that is nowhere the same as
// its mirror image; from the nearest texel, filtered, and drawn small from its MIP levels.
// Then a wide, a tall and a one texel wide texture, and a floor of the first one in perspective.
std::vector<Record> scene_wraps(unsigned, World& world) {
    auto paint = [](int u, int v) {
        bool side = v < 2 || (u < 2 && v < 12), stripe = ((u + 2 * v) >> 2) & 1;
        return side ? rgb565(250, 40, 40) : rgb565(40 + 6 * u, stripe ? 220 : 90, 40 + 6 * v);
    };
    Texture square = add_texture(world, 5, 5, true, paint), wide = add_texture(world, 5, 3, true, paint);
    Texture tall = add_texture(world, 2, 5, true, paint), thin = add_texture(world, 0, 4, true, paint);
    std::vector<Record> pb;
    auto quad = [&](double x, double y, double size, const Texture& tex, double over, Material m) {
        double w = 1 << tex.nu, h = 1 << tex.nv;
        m.texture = true, m.tex = tex;
        auto at = [&](double cx, double cy) {
            return Vertex{x + cx * size, y + cy * size, 0.5, 255, 255, 255, w * (0.5 + over * (cx - 0.5)), h * (0.5 + over * (cy - 0.5))};
        };
        submit(pb, at(0, 0), at(1, 0), at(1, 1), false, m);
        submit(pb, at(0, 0), at(1, 1), at(0, 1), false, m);
    };
    for (int how = 0; how < 3; how++) {
        for (int n = 0; n < 9; n++) {
            Material m;
            m.filter = how > 0, m.mip = m.trilinear = how == 2;
            m.wrap_u = n % 3, m.wrap_v = n / 3;
            quad(4 + 212 * how + 70 * (n % 3), 4 + 70 * (n / 3), 67, square, how == 2 ? 11.3 : 1.9, m);
        }
    }
    const Texture other[3] = {wide, tall, thin};
    for (int k = 0; k < 3; k++) {
        for (int n = 0; n < 6; n++) {
            Material m;
            m.wrap_u = n % 3, m.wrap_v = (n + 1 + n / 3) % 3, m.mip = m.trilinear = n >= 3;
            quad(4 + 106 * n, 218 + 52 * k, 50, other[k], n >= 3 ? 9.1 : 4.4, m);
        }
    }
    Material floor;
    floor.texture = true, floor.tex = square, floor.wrap_u = WRAP_CLAMP, floor.wrap_v = WRAP_MIRROR;
    Vertex a{200, 380, 0.6, 255, 255, 255, -500, 900, 12}, b{440, 380, 0.6, 255, 255, 255, 540, 900, 12};
    Vertex c{700, 500, 0.3, 255, 255, 255, 80, -60, 1}, d{-60, 500, 0.3, 255, 255, 255, -40, -60, 1};
    submit(pb, a, b, c, false, floor);
    submit(pb, a, c, d, false, floor);
    return pb;
}

// Translucent triangles (OUT-3 to OUT-6). Over a wall of coloured bands: a row of panels for each way to go over
// it, the alpha growing to the right. Below, panes standing in front of, in and behind opaque boxes, given before
// them as well as after. Then heaps of triangles of a few pixels on the same pixels, which come to the blender
// one right behind the other; one tile under twenty layers; one where sixty hidden triangles come before the one
// that is seen, so that the tile's own pixels are long done when it is found; and at the bottom everything at random.
std::vector<Record> scene_glass(unsigned seed, World& world) {
    Rng rng(seed);
    world.fog_colour = rgb565(120, 140, 170);
    for (int i = 0; i < 64; i++) world.fog[size_t(i)] = uint8_t(std::min(255, i * 5));
    Texture brick = add_texture(world, 5, 5, true, [](int u, int v) {
        return v % 8 == 0 || (u + (v / 8 % 2) * 8) % 16 == 0 ? rgb565(220, 220, 210) : rgb565(170 + u, 90, 60 + v);
    });
    std::vector<Record> pb;
    auto panel = [&](double x0, double y0, double w, double h, double z, int r, int g, int b, bool translucent, const Material& m = {}) {
        Vertex a{x0, y0, z, double(r), double(g), double(b)}, c = a, d = a, e = a;
        c.x += w, d.x += w, d.y += h, e.y += h;
        a.u = a.v = c.v = e.u = 0, c.u = d.u = w / 2, d.v = e.v = h / 2;
        submit(pb, a, c, d, translucent, m);
        submit(pb, a, d, e, translucent, m);
    };
    auto way = [](int blend, int alpha = 255, bool write = false) {
        Material m;
        m.blend = blend, m.alpha = alpha, m.depth_write = write;
        return m;
    };
    // The wall, and the panels.
    for (int i = 0; i < 20; i++) panel(32 * i, 0, 32, 210, 0.7, 255 * (i % 4) / 3, 255 * (i / 4 % 4) / 3, 60 + 40 * (i % 5), false);
    for (int row = 0; row < 4; row++)
        for (int n = 0; n < 9; n++) panel(10 + 70 * n, 8 + 50 * row, 60, 42, 0.5, 200, 120 + 15 * n, 60, true, way(row, row == 3 ? 255 : 255 * n / 8));

    // Panes and boxes, by turns.
    for (int n = 0; n < 6; n++) {
        double x = 10 + 104 * n;
        Material textured = way(1 + n % 3, 170);
        textured.texture = true, textured.tex = brick, textured.fog = n >= 3;
        panel(x, 220, 90, 60, 0.3 + 0.1 * n, 255, 255, 255, true, textured);           // before the box is given
        panel(x + 20, 230, 50, 70, 0.55, 60, 200, 90, false);
        panel(x + 40, 215, 50, 70, 0.5, 90, 90, 250, true, way(BLEND_ALPHA, 128, n % 2));   // may write depth
        panel(x + 30, 240, 60, 50, 0.52, 250, 90, 60, true, way(BLEND_ALPHA, 128));    // behind that
    }

    // Heaps: triangles that cover from one pixel to a few, all on the same ones.
    for (int heap = 0; heap < 30; heap++) {
        double x = 20.5 + 20 * heap, y = 310.5 + 7 * (heap % 3), big = 0.7 + heap % 5;
        int same = heap % 4;
        for (int n = 0; n < 16; n++) {
            Material m = way(heap < 15 ? 1 + n % 3 : same, 40 + 13 * n, n % 4 == 0);
            m.dither = n % 3 == 0;
            double z = 0.4 - (m.depth_write ? 0.001 * n : 0.05);
            double r = rng() % 256, g = rng() % 256, b = rng() % 256;
            submit(pb, {x - big, y - big, z, r, g, b}, {x + big, y - big, z, g, b, r}, {x, y + big, z, b, r, g}, true, m);
        }
    }

    // Twenty layers over one tile, the second of a row.
    for (int n = 0; n < 20; n++) panel(32, 352, 32, 32, 0.3, 40 + 10 * n, 255 - 10 * n, 90, true, way(n % 5 == 4 ? BLEND_ADD : BLEND_ALPHA, 30 + 5 * n));

    // Sixty behind an opaque panel, then one in front of it.
    panel(0, 416, 32, 32, 0.2, 70, 90, 110, false);
    for (int n = 0; n < 60; n++) {
        double x = 3 + n % 10 * 2.5, y = 420 + n / 10 * 4;
        submit(pb, {x, y, 0.5, 255, 0, 0}, {x + 3, y, 0.5, 255, 0, 0}, {x, y + 4, 0.5, 255, 0, 0}, true, way(BLEND_ALPHA, 128));
    }
    panel(4, 420, 24, 24, 0.1, 250, 240, 90, true, way(BLEND_ALPHA, 128));

    // Everything at random: every mode an opaque triangle has, in translucent ones. (A frame has 256 materials.)
    std::vector<Material> looks;
    for (int n = 0; n < 90; n++) {
        Material m = way(int(rng() % 4), int(rng() % 256), rng() % 3 == 0);
        m.depth_func = int(rng() % 4), m.fog = rng() % 2, m.dither = rng() % 2;
        if (rng() % 2) m.texture = true, m.tex = brick, m.filter = rng() % 4 != 0, m.trilinear = rng() % 2;
        looks.push_back(m);
    }
    for (int n = 0; n < 260; n++) {
        double x = uniform(rng, 80, SCREEN_W), y = uniform(rng, 350, SCREEN_H), big = uniform(rng, 4, 70), z = 0.3 + 0.1 * int(rng() % 4);
        size_t look = rng() % 90;
        bool translucent = look >= 30;
        const Material& m = looks[look];
        double r = rng() % 256, g = rng() % 256, b = rng() % 256, s = uniform(rng, 0.3, 4);
        submit(pb, {x, y - big, z, r, g, b, 0, 0, 1}, {x + big, y + big, z + 0.05, g, b, r, s * big, s * big, 1.5},
               {x - big, y + big, z, b, r, g, -s * big, s * big, 1}, translucent, m);
    }
    return pb;
}

// Textures with alpha (TEX-2, OUT-16). A field for each format (down), filter and way to go over what is there
// (across), the left half with the material's alpha at 255 and the right half less, over coloured bands. Below: one
// texture's words read as each of the formats, translucent and opaque; a fence that goes away from the eye, in
// fog; bushes that stand in each other, with and without depth write; at the bottom everything at random.
std::vector<Record> scene_sprites(unsigned seed, World& world) {
    Rng rng(seed);
    world.fog_colour = rgb565(150, 160, 190);
    for (int i = 0; i < 64; i++) world.fog[size_t(i)] = uint8_t(std::min(255, i * 4));
    auto w1555 = [](bool a, int r, int g, int b) { return uint16_t(int(a) << 15 | (r >> 3) << 10 | (g >> 3) << 5 | b >> 3); };
    static auto w4444 = [](int a, int r, int g, int b) { return uint16_t((a >> 4) << 12 | (r >> 4) << 8 | (g >> 4) << 4 | b >> 4); };
    static auto w15 = w1555;
    // A plain one, a fence of 1 bit whose holes have a colour nobody should see alone, a ball that fades out.
    Texture plain = add_texture(world, 5, 5, true, [](int u, int v) { return (u ^ v) & 8 ? rgb565(240, 200, 60) : rgb565(60 + 4 * u, 90, 200); });
    Texture fence = add_texture(world, 5, 5, true, [](int u, int v) {
        bool there = (u + v) % 16 < 4 || (u - v + 32) % 16 < 4;
        return w15(there, there ? 230 : 120, there ? 190 - 4 * v : 90, there ? 90 + 5 * u : 60);
    }, TEX_1555);
    Texture ball = add_texture(world, 5, 5, true, [](int u, int v) {
        double r = std::hypot(u - 15.5, v - 15.5);
        return w4444(int(std::clamp(300 - 19 * r, 0.0, 255.0)), 255, 40 + 6 * u, 40 + 6 * v);
    }, TEX_4444);
    Texture bush = add_texture(world, 6, 5, true, [](int u, int v) {
        unsigned leaf = unsigned(u / 3 * 7919 + v / 3 * 104729) % 11;
        return w15(leaf > 3 && std::hypot(u - 31.5, 2 * v - 31.5) < 31, 30 + int(leaf) * 8, 90 + int(leaf) * 14, 30);
    }, TEX_1555);
    const Texture* kinds[3] = {&plain, &fence, &ball};
    std::vector<Record> pb;
    auto panel = [&](double x0, double y0, double w, double h, double z, double u0, double v0, double u1, double v1, bool translucent,
                     const Material& m, int r = 255, int g = 255, int b = 255) {
        auto at = [&](double x, double y, double u, double v) { return Vertex{x, y, z, double(r), double(g), double(b), u, v}; };
        submit(pb, at(x0, y0, u0, v0), at(x0 + w, y0, u1, v0), at(x0 + w, y0 + h, u1, v1), translucent, m);
        submit(pb, at(x0, y0, u0, v0), at(x0 + w, y0 + h, u1, v1), at(x0, y0 + h, u0, v1), translucent, m);
    };
    auto look = [](const Texture& tex, int how, int blend, int alpha) {   // how: 0 the nearest texel, 1 filtered, 2 trilinear
        Material m;
        m.texture = true, m.tex = tex, m.filter = how > 0, m.mip = m.trilinear = how == 2;
        m.blend = blend, m.alpha = alpha, m.depth_write = false;
        return m;
    };
    for (int i = 0; i < 40; i++) panel(16 * i, 0, 16, 480, 0.9, 0, 0, 0, 0, false, Material{}, 60 * (i % 4), 80 * (i / 4 % 3), 50 + 40 * (i % 5));

    for (int kind = 0; kind < 3; kind++)
        for (int how = 0; how < 3; how++)
            for (int blend = 0; blend < 4; blend++)
                for (int half = 0; half < 2; half++) {
                    double x = 3 + 53 * (4 * how + blend) + 24 * half, y = 3 + 53 * kind, over = how == 2 ? 3.3 : 1.2;
                    panel(x, y, 24, 48, 0.5, 16 * over * half, 0, 16 * over * (half + 1), 32 * over, true, look(*kinds[kind], how, blend, half ? 150 : 255));
                }

    // The same words, whatever they are read as; the same texture on opaque triangles, where its alpha is nothing.
    for (int format = 0; format < 3; format++)
        for (int k = 0; k < 2; k++) {
            Texture same = k ? fence : ball;
            same.format = format;
            Material m = look(same, 1, BLEND_ALPHA, 255);
            panel(4 + 50 * format, 165 + 50 * k, 46, 46, 0.5, 0, 0, 32, 32, true, m);
            m.depth_write = true;
            panel(156 + 50 * format, 165 + 50 * k, 46, 46, 0.5, 0, 0, 32, 32, false, m, 255, 220, 200);
        }

    // The fence, from the eye to far away, twice, the second behind the first (given first).
    for (int k = 0; k < 2; k++) {
        Material m = look(fence, 2, BLEND_ALPHA, k ? 255 : 200);
        m.fog = true;
        double y = k ? 0 : -8;
        Vertex a{310, 160 + y, 0.1 + 0.05 * k, 255, 255, 255, 0, 0, 1}, b{636, 200 + y, 0.8, 255, 255, 255, 400, 0, 9};
        Vertex c{636, 222 + y, 0.8, 255, 255, 255, 400, 32, 9}, d{310, 262 + y, 0.1 + 0.05 * k, 255, 255, 255, 0, 32, 1};
        submit(pb, a, b, c, true, m);
        submit(pb, a, c, d, true, m);
    }

    // Bushes: far ones first. Those that write depth hide what comes behind them later, holes and all.
    for (int n = 0; n < 24; n++) {
        Material m = look(bush, 1 + n % 2, BLEND_ALPHA, 255);
        m.depth_write = n % 5 == 4;
        double size = 40 + 2 * n;
        panel(10 + 137 * n % 560, 330 - size, 1.6 * size, size, 0.6 - 0.02 * (n ^ 1), 0, 0, 64, 32, true, m, 160 + 4 * n, 160 + 4 * n, 160 + 4 * n);
    }

    // Everything at random, some without a texture in between.
    std::vector<Material> looks;
    for (int n = 0; n < 70; n++) {
        Material m = look(n % 7 == 0 ? bush : *kinds[rng() % 3], int(rng() % 3), int(rng() % 4), int(rng() % 256));
        m.texture = n % 6 != 5;
        m.tex.format = n % 4 == 0 ? int(rng() % 3) : m.tex.format;
        m.wrap_u = int(rng() % 3), m.wrap_v = int(rng() % 3);
        m.fog = rng() % 3 == 0, m.dither = rng() % 4 != 0, m.depth_write = rng() % 3 == 0;
        looks.push_back(m);
    }
    for (int n = 0; n < 420; n++) {
        double x = uniform(rng, 0, SCREEN_W), y = uniform(rng, 350, SCREEN_H), big = uniform(rng, 4, 50), z = uniform(rng, 0.1, 0.85);
        double r = rng() % 256, g = rng() % 256, b = rng() % 256, s = uniform(rng, 0.2, 3), u = uniform(rng, -40, 40), v = uniform(rng, -40, 40);
        submit(pb, {x, y - big, z, r, g, b, u, v, 1}, {x + big, y + big, z + 0.05, g, b, r, u + s * big, v + s * big, 1.5},
               {x - big, y + big, z, b, r, g, u - s * big, v + s * big, 1}, n % 8 != 0, looks[rng() % looks.size()]);
    }
    return pb;
}

// A bush of 64 x 32 texels: leaves of one bit, or (4444) with edges that fade, holes between them.
Texture bush_texture(World& world, int format) {
    static auto there = [](int u, int v) { return unsigned(u / 3 * 7919 + v / 3 * 104729) % 11 > 3 && std::hypot(u - 31.5, 2 * v - 31.5) < 31; };
    if (format == TEX_1555)
        return add_texture(world, 6, 5, true, [](int u, int v) { return uint16_t(int(there(u, v)) << 15 | (4 + u / 8) << 10 | (12 + u % 3 * 5) << 5 | 4); }, format);
    return add_texture(world, 6, 5, true, [](int u, int v) {
        int alpha = 0;
        for (int k = 0; k < 9; k++) alpha += there(u + k % 3 - 1, v + k / 3 - 1);
        return uint16_t(alpha * 15 / 9 << 12 | (4 + v / 4) << 8 | (6 + u % 3 * 4) << 4 | 3);
    }, format);
}

void rectangle(std::vector<Record>& pb, double x, double y, double w, double h, double z, double u, double v, bool translucent, const Material& m,
               double r = 255, double g = 255, double b = 255) {
    auto at = [&](double cx, double cy) { return Vertex{x + cx * w, y + cy * h, z, r, g, b, u * cx, v * cy}; };
    submit(pb, at(0, 0), at(1, 0), at(1, 1), translucent, m);
    submit(pb, at(0, 0), at(1, 1), at(0, 1), translucent, m);
}

// Two textures at each pixel. Squares side by side in perspective, each with a pair of its own: the six functions, the first
// texture with every filter or none at all, the second with every filter, format and wrap mode, by the first pair of coordinates (with each
// factor) or the second. From seed 5 on some are in fog, and small triangles are strewn over the lower half, most of them translucent, with one texture, two or
// none, so that all kinds of pixels follow each other closely. (Without those, the image is that of two passes: test.cpp.)
std::vector<Record> scene_pairs(unsigned seed, World& world) {
    Rng rng(seed);
    world.fog_colour = rgb565(130, 150, 180);
    for (int i = 0; i < 64; i++) world.fog[size_t(i)] = uint8_t(std::min(255, i * 5));
    const Texture brick = add_texture(world, 6, 6, true, brick_texel), flat = add_texture(world, 5, 5, false, floor_texel);
    const Texture light = add_texture(world, 4, 4, false, [](int u, int v) {
        int d = (2 * u - 15) * (2 * u - 15) + (2 * v - 11) * (2 * v - 11), c = std::max(20, 255 - d * 2 / 3);
        return rgb565(c, c * 15 / 16, c * 3 / 4);
    });
    const Texture grain = add_texture(world, 5, 3, true, [](int u, int v) { return rgb565(90 + 7 * (u * 5 % 11), 120 + 9 * (v * 3 % 7), 100 + 5 * ((u ^ v) % 16)); });
    const Texture hard = bush_texture(world, TEX_1555), soft = bush_texture(world, TEX_4444);
    const Texture firsts[4] = {brick, flat, soft, hard}, seconds[5] = {light, grain, hard, soft, brick};
    auto filters = [](Material& m, int how) {      // 0 nearest, 1 bilinear, 2 bilinear from the nearest level, 3 trilinear, 4 trilinear at a fixed level
        m.texture = true, m.filter = how > 0, m.mip = how == 2 || how == 3, m.trilinear = how >= 3;
        if (how == 4) m.level = 1;
    };
    auto pair = [&](int n) {
        Material m;
        filters(m, n / 6 % 5);
        m.tex = firsts[rng() % 4], m.texture = n % 9 != 8;
        m.wrap_u = int(rng() % 3), m.wrap_v = int(rng() % 3);
        Material two;
        filters(two, int(rng() % 5));
        two.tex = seconds[n % 5];
        two.wrap_u = int(rng() % 3), two.wrap_v = int(rng() % 3);
        two.blend = n % 6, two.alpha = 80 + int(rng() % 176);
        two.pair = int(rng() % 2), two.scale = int(rng() % 4);
        two.mip_bias = int(rng() % 3) - 1;
        m.dither = rng() % 4 != 0;
        m.second = std::make_shared<Material>(two);
        return m;
    };
    std::vector<Record> pb;
    for (int n = 0; n < 72; n++) {
        Material m = pair(n);
        m.fog = seed >= 5 && n % 3 == 0;
        double x = 3 + 71 * (n % 9), y = 3 + 59.5 * (n / 9), w = 67, h = 55, far = 1 + 0.4 * (n % 7), side = 20 + 12 * (rng() % 5);
        auto at = [&](double cx, double cy, double z, double away) {
            Vertex v{x + cx * w, y + cy * h, z, 160 + 90 * cx, 250 - 60 * cy, 200, side * cx - 8, side * cy - 8, away};
            v.u2 = 40 * cy - 4, v.v2 = 30 * cx + 10 * cy;
            return v;
        };
        Vertex a = at(0, 0, 0.7, far), b = at(1, 0.1, 0.5, 1 + far / 2), c = at(0.95, 1, 0.3, 1), d = at(0, 0.9, 0.4, 1.2);
        submit(pb, a, b, c, false, m), submit(pb, a, c, d, false, m);
    }
    if (seed < 5) return pb;
    std::vector<Material> looks;
    for (int n = 0; n < 60; n++) {
        Material m = pair(n);
        if (n % 4 == 3) m.second = nullptr;
        m.fog = rng() % 3 == 0, m.depth_write = rng() % 3 == 0;
        m.blend = int(rng() % 6), m.alpha = 60 + int(rng() % 196), m.alpha_ref = n % 5 == 4 ? 100 : 0;
        looks.push_back(m);
    }
    for (int n = 0; n < 400; n++) {
        double x = uniform(rng, 0, SCREEN_W), y = uniform(rng, 250, SCREEN_H), big = uniform(rng, 2, 36), z = uniform(rng, 0.1, 0.6);
        double r = rng() % 256, g = rng() % 256, b = rng() % 256, s = uniform(rng, 0.2, 2), u = uniform(rng, -20, 20), v = uniform(rng, -20, 20);
        Vertex p{x, y - big, z, r, g, b, u, v, 1}, q{x + big, y + big, z + 0.05, g, b, r, u + s * big, v + s * big, 1.5},
               o{x - big, y + big, z, b, r, g, u - s * big, v + s * big, 1};
        p.u2 = v, p.v2 = u, q.u2 = v + big / 2, q.v2 = u, o.u2 = v, o.v2 = u + big / 3;
        submit(pb, p, q, o, n % 5 != 0, looks[rng() % looks.size()]);
    }
    return pb;
}

// Vertex colour and vertex alpha with one texture and with two, in every combination: 96 squares, a material each. With an odd
// seed some have the vertex colour last; from seed 5 on there is fog, and small translucent triangles over them.
std::vector<Record> scene_combines(unsigned seed, World& world) {
    Rng rng(seed);
    world.fog_colour = rgb565(120, 150, 190);
    for (int i = 0; i < 64; i++) world.fog[size_t(i)] = uint8_t(std::min(255, i * 5));
    const Texture brick = add_texture(world, 6, 6, true, brick_texel), flat = add_texture(world, 5, 5, false, floor_texel);
    const Texture grain = add_texture(world, 5, 3, true, [](int u, int v) { return rgb565(90 + 7 * (u * 5 % 11), 120 + 9 * (v * 3 % 7), 100 + 5 * ((u ^ v) % 16)); });
    const Texture hard = bush_texture(world, TEX_1555), soft = bush_texture(world, TEX_4444);
    const Texture all[5] = {soft, brick, hard, grain, flat};
    auto filters = [](Material& m, int how) {
        m.texture = true, m.filter = how > 0, m.mip = m.trilinear = how == 2;
    };
    auto look = [&](int n) {
        Material m;
        filters(m, int(rng() % 3));
        m.texture = n % 8 != 5 && n % 16 != 15, m.tex = all[n % 5];
        m.combine = n % 6, m.color_last = seed % 2 && n / 6 % 2;
        m.dither = rng() % 4 != 0;
        if (n % 4 == 3) return m;
        Material two;
        filters(two, int(rng() % 3));
        two.tex = all[rng() % 5], two.pair = int(rng() % 2);
        two.blend = n % 3 ? BLEND_ALPHA : int(rng() % 6), two.alpha = rng() % 2 ? 255 : 60 + int(rng() % 190);
        two.no_tex_alpha = n / 2 % 2, two.no_vtx_alpha = n / 4 % 2;
        m.second = std::make_shared<Material>(two);
        return m;
    };
    auto any = [&] { return rng() % 3 ? double(rng() % 256) : rng() % 2 ? 255.0 : 0.0; };
    std::vector<Record> pb;
    for (int n = 0; n < 96; n++) {
        Material m = look(n);
        m.fog = seed >= 5 && n % 3 == 0;
        double x = 2 + 53 * (n % 12), y = 2 + 59.5 * (n / 12), w = 50, h = 56, far = 1 + 0.4 * (n % 7), side = 24 + 12 * (rng() % 4);
        auto at = [&](double cx, double cy, double z, double away) {
            Vertex v{x + cx * w, y + cy * h, z, any(), any(), any(), side * cx - 8, side * cy - 8, away};
            v.u2 = 40 * cy - 4, v.v2 = 30 * cx + 10 * cy, v.a = any();
            return v;
        };
        Vertex a = at(0, 0, 0.7, far), b = at(1, 0.1, 0.5, 1 + far / 2), c = at(0.95, 1, 0.3, 1), d = at(0, 0.9, 0.4, 1.2);
        if (n % 2) submit(pb, a, b, c, false, m), submit(pb, a, c, d, false, m);
        else submit(pb, a, c, b, false, m), submit(pb, a, d, c, false, m);        // the other winding
    }
    if (seed < 5) return pb;
    std::vector<Material> looks;
    for (int n = 0; n < 64; n++) {
        Material m = look(n);
        m.fog = rng() % 3 == 0, m.depth_write = rng() % 3 == 0;
        m.blend = n % 3 ? BLEND_ALPHA : int(rng() % 6), m.alpha = 60 + int(rng() % 196), m.alpha_ref = n % 5 == 4 ? 90 : 0;
        m.no_tex_alpha = rng() % 3 == 0, m.no_vtx_alpha = rng() % 4 == 0;
        looks.push_back(m);
    }
    for (int n = 0; n < 500; n++) {
        double x = uniform(rng, 0, SCREEN_W), y = uniform(rng, 200, SCREEN_H), big = uniform(rng, 2, 36), z = uniform(rng, 0.1, 0.6);
        double s = uniform(rng, 0.2, 2), u = uniform(rng, -20, 20), v = uniform(rng, -20, 20);
        Vertex p{x, y - big, z, any(), any(), any(), u, v, 1}, q{x + big, y + big, z + 0.05, any(), any(), any(), u + s * big, v + s * big, 1.5},
               o{x - big, y + big, z, any(), any(), any(), u - s * big, v + s * big, 1};
        p.u2 = v, p.v2 = u, q.u2 = v + big / 2, q.v2 = u, o.u2 = v, o.v2 = u + big / 3;
        p.a = any(), q.a = any(), o.a = any();
        const Material& m = looks[rng() % looks.size()];
        if (n % 2) submit(pb, p, q, o, n % 6 != 0, m);
        else submit(pb, p, o, q, n % 6 != 0, m);
    }
    return pb;
}

// What vertex alpha and the colour combine modes are for.
std::vector<Record> scene_fades(unsigned seed, World& world) {
    Rng rng(seed);
    const Texture brick = add_texture(world, 6, 6, true, brick_texel);
    const Texture grass = add_texture(world, 6, 6, true, [](int u, int v) { int n = (u * 37 ^ v * 91 ^ u * v) & 31; return rgb565(50 + n, 120 + 2 * n, 40 + n / 2); });
    const Texture sand = add_texture(world, 6, 6, true, [](int u, int v) { int n = (u * 53 ^ v * 29 ^ (u + v) * 7) & 31; return rgb565(205 + n, 180 + n, 120 + n); });
    const Texture glow = add_texture(world, 5, 5, false, [](int u, int v) {
        int d = (2 * u - 31) * (2 * u - 31) + (2 * v - 31) * (2 * v - 31), c = std::max(0, 255 - d / 3);
        return rgb565(c, c * 3 / 4, c / 3);
    });
    const Texture ring = add_texture(world, 6, 6, true, [](int u, int v) {      // a logo: a ring and a dot, soft at the edge
        double r = std::hypot(u - 31.5, v - 31.5), in = std::max(8 - std::fabs(r - 22), 9 - r);
        int a = std::clamp(int(in * 5), 0, 15);
        return uint16_t(a << 12 | 15 << 8 | (r < 12 ? 13 : 4) << 4 | 2);
    }, TEX_4444);
    std::vector<Record> pb;
    auto quad = [&](double x, double y, double w, double h, double z, const Material& m, bool translucent, double texels, auto corner) {
        Vertex v[4];
        for (int i = 0; i < 4; i++) {
            double cx = i == 1 || i == 2, cy = i > 1;
            v[i] = Vertex{x + cx * w, y + cy * h, z, 255, 255, 255, texels * cx, texels * cy * h / w, 1};
            v[i].u2 = v[i].u, v[i].v2 = v[i].v;
            corner(v[i], cx, cy);
        }
        submit(pb, v[0], v[1], v[2], translucent, m), submit(pb, v[0], v[2], v[3], translucent, m);
    };
    auto of = [](const Texture& t) { Material m; m.texture = true, m.tex = t; return m; };

    // Above: the ground, grass and sand mixed by an alpha at the corners of 32 squares, and lit as a whole by the vertices' colour.
    Material ground = of(grass), over = of(sand);
    over.blend = BLEND_ALPHA, over.no_tex_alpha = true, over.pair = 1;
    ground.second = std::make_shared<Material>(over), ground.color_last = true;
    double mix[5][9], light[5][9];
    for (int j = 0; j < 5; j++)
        for (int i = 0; i < 9; i++) mix[j][i] = std::clamp(127 + 220 * std::sin(i * 0.9 + seed) * std::cos(j * 1.3), 0.0, 255.0), light[j][i] = 110 + 145 * std::fabs(std::sin(0.45 * i + 0.3 * j));
    for (int j = 0; j < 4; j++)
        for (int i = 0; i < 8; i++)
            quad(40 * i, 40 * j, 40, 40, 0.9, ground, false, 64, [&](Vertex& v, double cx, double cy) {
                int a = i + int(cx), b = j + int(cy);
                v.a = mix[b][a], v.r = light[b][a], v.g = light[b][a] * 0.95, v.b = light[b][a] * 0.85;
            });
    // Beside it: the colour combine modes, bricks with a vertex colour from black to white; decal and texture alone with the logo.
    for (int mode = 0; mode < 6; mode++) {
        Material m = of(mode < 4 ? brick : ring);
        m.combine = mode;
        quad(324 + 158 * (mode % 2), 54 * (mode / 2), 154, 50, 0.9, m, false, 128, [&](Vertex& v, double cx, double) {
            v.r = mode == 4 ? 40 : 255 * cx, v.g = mode == 4 ? 60 : 255 * cx, v.b = mode == 4 ? 200 : 255 * cx;
        });
    }
    // Below: a wall, and over it smoke that goes to nothing at its rim, the same faded as a whole by the material, a glow that is added,
    // a strip that fades out to the right, logos on paint that fade with it or not, and a cut-out by the vertices' alpha.
    quad(0, 164, 640, 316, 0.95, of(brick), false, 420, [](Vertex& v, double, double cy) { v.r = v.g = v.b = 130 + 80 * cy; });
    auto cloud = [&](double x, double y, double big, const Material& m, double grey) {
        for (int puff = 0; puff < 6; puff++) {
            double px = x + uniform(rng, -0.6, 0.6) * big, py = y + uniform(rng, -0.4, 0.4) * big, r = big * uniform(rng, 0.45, 0.8), z = uniform(rng, 0.3, 0.6);
            for (int i = 0; i < 15; i++) {
                auto rim = [&](int k) {
                    double a = k * 2 * 3.14159265358979 / 15;
                    Vertex v{px + r * std::cos(a), py + r * std::sin(a), z, grey, grey, grey};
                    v.a = 0;
                    return v;
                };
                Vertex mid{px, py, z, grey + 20, grey + 20, grey + 20};
                mid.a = 170;
                submit(pb, mid, rim(i), rim(i + 1), true, m);
            }
        }
    };
    Material smoke;
    smoke.blend = BLEND_ALPHA, smoke.depth_write = false;
    cloud(110, 250, 80, smoke, 200);
    smoke.alpha = 110;
    cloud(300, 250, 80, smoke, 200);
    Material shine = of(glow);
    shine.mip = shine.trilinear = false, shine.blend = BLEND_ADD, shine.depth_write = false;
    quad(420, 180, 140, 140, 0.5, shine, true, 32, [](Vertex& v, double cx, double) { v.a = 255 - 200 * cx; });
    Material strip = of(sand);
    strip.blend = BLEND_ALPHA;
    quad(20, 350, 280, 50, 0.4, strip, true, 256, [](Vertex& v, double cx, double) { v.a = 255 * (1 - cx); });
    for (int n = 0; n < 4; n++) {
        Material logo = of(ring);
        logo.combine = COMBINE_DECAL, logo.blend = BLEND_ALPHA, logo.no_tex_alpha = n != 1, logo.no_vtx_alpha = n == 3;
        quad(20 + 72 * n, 408, 66, 66, 0.4, logo, true, 64, [&](Vertex& v, double cx, double) {
            v.r = n < 2 ? 40 : 190, v.g = 50, v.b = n < 2 ? 190 : 40, v.a = n > 1 ? 255 * (1 - cx) : 255;
        });
    }
    Material cut = of(grass);
    cut.alpha_ref = 128;
    for (int n = 0; n < 3; n++) quad(330 + 100 * n, 350, 90, 120, 0.4, cut, true, 64, [&](Vertex& v, double cx, double cy) { v.a = 255 * (n == 0 ? cx : n == 1 ? cy : (cx + cy) / 2); });
    return pb;
}

// Vertex colour and alpha in perspective (Material::persp_color): on the left a floor and a wall as they are with it, on the right the
// same without. Two triangles each, which linear colour shows by the seam between them.
std::vector<Record> scene_corners(unsigned seed, World& world) {
    const Texture grass = add_texture(world, 6, 6, true, [](int u, int v) { int n = (u * 37 ^ v * 91 ^ u * v) & 31; return rgb565(50 + n, 120 + 2 * n, 40 + n / 2); });
    const Texture sand = add_texture(world, 6, 6, true, [](int u, int v) { int n = (u * 53 ^ v * 29 ^ (u + v) * 7) & 31; return rgb565(205 + n, 180 + n, 120 + n); });
    std::vector<Record> pb;
    const double turn = 0.05 * (seed % 5) - 0.05;
    for (int side = 0; side < 2; side++) {
        const double left = 320 * side;
        // A place in the room: x to the right, y up, z away from the eye, by a camera in each half of the screen.
        auto at = [&](double x, double y, double z, double r, double g, double b, double a, double u, double v) {
            Vertex p{left + 160 + 170 * (x + turn) / z, 0, 1 - 0.9 / z, r, g, b, u, v, z};
            p.y = 240 - 240 * y / z, p.a = a, p.u2 = u, p.v2 = v;
            return p;
        };
        auto quad = [&](Vertex a, Vertex b, Vertex c, Vertex d, const Material& m, bool translucent = false) {
            submit(pb, a, b, c, translucent, m), submit(pb, a, c, d, translucent, m);
        };
        Material ground, over;
        ground.texture = true, ground.tex = grass, ground.persp_color = !side, ground.color_last = true;
        over.texture = true, over.tex = sand, over.blend = BLEND_ALPHA, over.no_tex_alpha = true;
        ground.second = std::make_shared<Material>(over);
        // The floor: sand on its left side, grass on its right, lit at one corner; a wall of colour alone; a pane that fades to the back.
        quad(at(-1, -1, 1.1, 255, 255, 255, 255, 0, 0), at(1, -1, 1.1, 150, 150, 170, 0, 128, 0), at(1, -1, 9, 110, 110, 140, 0, 128, 500), at(-1, -1, 9, 255, 230, 180, 255, 0, 500), ground);
        Material wall;
        wall.persp_color = !side;
        quad(at(1, -1, 1.1, 250, 60, 40, 255, 0, 0), at(1, 1, 1.1, 250, 220, 40, 255, 0, 0), at(1, 1, 9, 40, 220, 60, 255, 0, 0), at(1, -1, 9, 30, 40, 230, 255, 0, 0), wall);
        Material pane;
        pane.persp_color = !side, pane.blend = BLEND_ALPHA, pane.depth_write = false;
        quad(at(-1, -1, 1.1, 90, 140, 255, 255, 0, 0), at(-1, 1, 1.1, 90, 140, 255, 255, 0, 0), at(-1, 1, 9, 255, 255, 255, 0, 0, 0), at(-1, -1, 9, 255, 255, 255, 0, 0, 0), pane, true);
    }
    return pb;
}

// Vertex colour and alpha in perspective in every combination: triangles seen at every angle, up to 8 times as far at one vertex as at another,
// without a texture 1,000 times, with no texture, one and two, opaque and translucent, and one in four linear.
std::vector<Record> scene_tilts(unsigned seed, World& world) {
    Rng rng(seed);
    const Texture brick = add_texture(world, 6, 6, true, brick_texel), flat = add_texture(world, 5, 5, false, floor_texel), soft = bush_texture(world, TEX_4444);
    const Texture all[3] = {brick, flat, soft};
    auto any = [&] { return rng() % 3 ? double(rng() % 256) : rng() % 2 ? 255.0 : 0.0; };
    std::vector<Record> pb;
    std::vector<Material> looks;
    for (int n = 0; n < 120; n++) {
        Material m;
        auto filters = [&](Material& of) { int how = int(rng() % 3); of.texture = true, of.tex = all[rng() % 3], of.filter = how > 0, of.mip = of.trilinear = how == 2; };
        if (n % 7 > 2) filters(m);
        if (n % 5 > 2) {
            Material two;
            filters(two);
            two.blend = rng() % 2 ? BLEND_ALPHA : int(rng() % 6), two.pair = int(rng() % 2), two.no_tex_alpha = rng() % 2, two.no_vtx_alpha = rng() % 4 == 0;
            m.second = std::make_shared<Material>(two);
            m.color_last = m.texture && rng() % 2;
        }
        m.persp_color = n % 4 != 3, m.combine = m.texture ? int(rng() % 6) : 0;
        const bool translucent = n % 3 == 0;
        m.blend = rng() % 3 ? BLEND_ALPHA : int(rng() % 6), m.alpha = rng() % 2 ? 255 : int(rng() % 256), m.depth_write = !translucent;
        looks.push_back(m);
    }
    for (int n = 0; n < 700; n++) {
        const Material& m = looks[size_t(n % 120)];
        const double big = n < 300 ? 140 : 40, x = uniform(rng, 0, SCREEN_W), y = uniform(rng, 0, SCREEN_H), far = std::pow(10, uniform(rng, 0, m.texture || m.second ? 0.9 : n % 2 ? 3 : 1.3));
        const double still = any();                     // some have one colour, or one alpha, at all three
        const bool one = rng() % 8 == 0, solid = rng() % 3 == 0;
        Vertex v[3];
        for (int i = 0; i < 3; i++) {
            v[i] = Vertex{x + uniform(rng, -big, big), y + uniform(rng, -big, big), uniform(rng, 0.1, 0.9), any(), any(), any(), uniform(rng, -60, 60), uniform(rng, -60, 60), i == 0 ? 1 : i == 1 ? far : uniform(rng, 1, far)};
            v[i].u2 = v[i].v, v[i].v2 = v[i].u, v[i].a = solid ? 255 : any();
            if (one) v[i].r = v[i].g = v[i].b = v[i].a = still;
        }
        if (std::fabs((v[1].x - v[0].x) * (v[2].y - v[0].y) - (v[2].x - v[0].x) * (v[1].y - v[0].y)) < 0.4 * big * big) continue;      // (no slivers)
        submit(pb, v[0], v[1], v[2], !m.depth_write, m);
    }
    return pb;
}

// Textures with holes, drawn with an alpha test (docs/design.md, "Cut-outs").
std::vector<Record> scene_leaves(unsigned seed, World& world) {
    Rng rng(seed);
    world.fog_colour = rgb565(150, 160, 190);
    for (int i = 0; i < 64; i++) world.fog[size_t(i)] = uint8_t(std::min(255, i * 4));
    const Texture hard = bush_texture(world, TEX_1555), soft = bush_texture(world, TEX_4444);
    const Texture plain = add_texture(world, 5, 5, true, [](int u, int v) { return (u ^ v) & 8 ? rgb565(240, 200, 60) : rgb565(200, 90, 40 + 6 * u); });
    std::vector<Record> pb;
    auto look = [](const Texture& tex, int how, int blend, int ref, int alpha = 255) {   // how: 0 the nearest texel, 1 filtered, 2 trilinear
        Material m;
        m.texture = true, m.tex = tex, m.filter = how > 0, m.mip = m.trilinear = how == 2;
        m.blend = blend, m.alpha = alpha, m.alpha_ref = ref;
        return m;
    };
    for (int i = 0; i < 40; i++) rectangle(pb, 16 * i, 0, 16, 480, 0.9, 0, 0, false, Material{}, 60 * (i % 4), 80 * (i / 4 % 3), 90 + 40 * (i % 5));

    // One after the other: references, ways to blend, filters. Behind each, given after it, a plate that must be
    // seen through its holes.
    const int refs[8] = {0, 1, 2, 64, 128, 200, 254, 255};
    for (int row = 0; row < 3; row++)
        for (int k = 0; k < 8; k++) {
            double x = 3 + 79 * k, y = 3 + 44 * row;
            rectangle(pb, x, y, 74, 40, 0.4, 64, 32, true, look(row == 1 ? hard : soft, (k + row) % 3, (k + row) % 4, refs[k], k % 2 ? 255 : 220));
            Material plate;
            plate.blend = row == 2 ? BLEND_ALPHA : BLEND_REPLACE, plate.alpha = 160;
            rectangle(pb, x + 8, y + 6, 58, 28, 0.6, 0, 0, true, plate, 230, 60 + 20 * k, 40);
        }

    // On the leaves and nowhere else: a second texture where the depth is equal; its own holes, too. Glass in front of
    // leaves and behind them. A leaf without depth write, and one without depth test.
    for (int k = 0; k < 6; k++) {
        double x = 4 + 106 * k, y = 138;
        Material leaf = look(k % 2 ? soft : hard, 1, BLEND_REPLACE, 128);
        leaf.depth_write = k != 4;
        if (k == 5) leaf.depth_func = DEPTH_ALWAYS, leaf.depth_write = false;
        if (k == 5) rectangle(pb, x + 20, y + 10, 60, 40, 0.2, 0, 0, true, Material{}, 40, 40, 160);
        if (k == 3) {
            Material pane;
            pane.blend = BLEND_ALPHA, pane.alpha = 128, pane.depth_write = false;
            rectangle(pb, x + 10, y + 10, 60, 40, 0.6, 0, 0, true, pane, 255, 255, 255);
        }
        rectangle(pb, x, y, 100, 60, 0.5, 64, 32, true, leaf);
        if (k < 3) {
            Material again = k == 2 ? look(soft, 0, BLEND_REPLACE, 250) : look(plain, 1, k ? BLEND_MODULATE : BLEND_REPLACE, 0);
            again.depth_func = k == 1 ? DEPTH_LEQUAL : DEPTH_EQUAL;
            rectangle(pb, x, y, 100, 60, 0.5, 48, 48, true, again, 255, 200, 200);
        }
        rectangle(pb, x + 30, y + 4, 40, 52, 0.7, 32, 32, true, look(plain, 1, BLEND_REPLACE, 0));
    }

    // A whole hedge, nearest first, last or anyhow, trees, and what stands behind it given last. The far ones in fog.
    for (int n = 0; n < 90; n++) {
        double z = n < 30 ? 0.2 + 0.015 * n : n < 60 ? 0.65 - 0.015 * (n - 30) : uniform(rng, 0.2, 0.65), size = 70 - 60 * z;
        Material m = look(n % 4 == 3 ? soft : hard, 1 + (n % 5 == 0), n % 4 == 3 ? BLEND_ALPHA : BLEND_REPLACE, n % 4 == 3 ? 40 : 128);
        m.fog = n % 3 == 0;
        double shade = 120 + 1.5 * n;
        rectangle(pb, uniform(rng, -20, 620), 330 - size - 40 * z, 1.7 * size, size, z, 64, 32, true, m, shade, shade, shade);
    }
    for (int k = 0; k < 10; k++) rectangle(pb, 64 * k + 10, 240, 34, 90, 0.75, 32, 64, true, look(plain, 1, BLEND_REPLACE, 0), 160, 255, 160 + 9 * k);

    // Everything at random, on few depths, so that equal ones meet.
    std::vector<Material> looks;
    for (int n = 0; n < 80; n++) {
        Material m = look(n % 3 == 0 ? plain : n % 3 == 1 ? hard : soft, int(rng() % 3), int(rng() % 4), rng() % 3 ? int(rng() % 256) : 0, int(rng() % 4 ? 255 : rng() % 256));
        m.texture = n % 7 != 6;
        m.depth_func = int(rng() % 4), m.depth_write = rng() % 4 != 0 && !(m.depth_func == DEPTH_ALWAYS && m.alpha_ref);
        m.fog = rng() % 4 == 0, m.dither = rng() % 4 != 0;
        looks.push_back(m);
    }
    for (int n = 0; n < 170; n++) {
        double x = std::floor(uniform(rng, -20, 620)), y = std::floor(uniform(rng, 335, 470)), w = uniform(rng, 16, 90), h = uniform(rng, 16, 70), z = 0.1 + 0.1 * int(rng() % 7);
        for (int again = 1 + int(rng() % 3); again; again--)     // the same place, with another look
            rectangle(pb, x, y, w, h, z, 64, 32, n % 8 != 0, looks[rng() % looks.size()], rng() % 256, rng() % 256, rng() % 256);
    }
    return pb;
}

// Many leaves over an opaque ground, to be timed. The seed's tens: how many and how large; its ones: 0 nearest
// first, 1 at random, 2 farthest first, 5 to 7 the same with trilinear filtering.
std::vector<Record> scene_forest(unsigned seed, World& world) {
    static const std::pair<int, double> kinds[3] = {{400, 60}, {100, 90}, {900, 24}};
    auto [count, size] = kinds[seed / 10 % 3];
    Rng rng(3);
    Material leaf;
    leaf.texture = true, leaf.tex = bush_texture(world, TEX_1555), leaf.trilinear = seed % 10 >= 5, leaf.alpha_ref = 128;
    std::vector<std::array<double, 3>> at;
    for (int i = 0; i < count; i++) {
        double x = uniform(rng, -60, 640), y = uniform(rng, 160, 460), z = uniform(rng, 0.1, 0.8);
        at.push_back({z, x, y});
    }
    int order = int(seed % 5);
    if (order != 1) std::sort(at.begin(), at.end());
    if (order == 2) std::reverse(at.begin(), at.end());
    std::vector<Record> pb;
    for (int i = 0; i < 20; i++) rectangle(pb, 32 * i, 240 + 60 * (i % 3), 32, 240, 0.35 + 0.02 * i, 0, 0, false, Material{}, 90 + 4 * i, 70, 40);
    for (auto [z, x, y] : at) rectangle(pb, x, y, 1.6 * size, size, z, 64, 32, true, leaf, 255 - 200 * z, 255 - 200 * z, 255 - 200 * z);
    return pb;
}

// No triangle at all: the background everywhere. (How the PC fills the screen: sw/host/hostlink.py, pvr_fill.)
std::vector<Record> scene_empty(unsigned, World&) { return {}; }
std::vector<Record> scene_small(unsigned seed, World&) { return random_triangles(seed, 4000, 12); }
std::vector<Record> scene_large(unsigned seed, World&) { return random_triangles(seed, 300, 300); }

// One layer over the whole screen: a grid of squares with every inner vertex
// moved a little, each square split in two. Every pixel is in exactly one
// triangle.
std::vector<Record> sheet(Rng& rng, int cell, double z_near, double z_far, std::vector<Record> pb = {}) {
    int nx = SCREEN_W / cell, ny = SCREEN_H / cell;
    std::vector<Vertex> grid((nx + 1) * (ny + 1));
    for (int j = 0; j <= ny; j++) {
        for (int i = 0; i <= nx; i++) {
            bool inner = i > 0 && i < nx && j > 0 && j < ny;
            // Less than a quarter of a square, or a square could fold over the
            // line it is split along and its two halves overlap.
            double jitter = inner ? cell * 0.2 : 0;
            // Sixteenths exactly, so that rounding moves no vertex.
            double x = std::round((i * cell + uniform(rng, -jitter, jitter)) * 16) / 16;
            double y = std::round((j * cell + uniform(rng, -jitter, jitter)) * 16) / 16;
            grid[j * (nx + 1) + i] = {x, y, uniform(rng, z_near, z_far)};
        }
    }
    for (int j = 0; j < ny; j++) {
        for (int i = 0; i < nx; i++) {
            Vertex a = grid[j * (nx + 1) + i], b = grid[j * (nx + 1) + i + 1];
            Vertex c = grid[(j + 1) * (nx + 1) + i], d = grid[(j + 1) * (nx + 1) + i + 1];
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

// Two triangles over the whole screen, of one flat colour that the seed chooses.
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
// Texels made up from their coordinates: floor tiles with a seam, bricks, a band.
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

// A wall of its own for each of twelve: `k` turns the bricks' colour.
template <int k> uint16_t wall_texel(int u, int v) {
    uint16_t c = brick_texel(u + 3 * k, v);
    Rgb p = expand565(c);
    return k % 3 == 0 ? rgb565(p.r - 8 * (k / 3), p.g, p.b) : k % 3 == 1 ? rgb565(p.g, p.r - 8 * (k / 3), p.b) : rgb565(p.b, p.g, p.r - 8 * (k / 3));
}
uint16_t (*const wall_texels[12])(int, int) = {wall_texel<0>, wall_texel<1>, wall_texel<2>, wall_texel<3>, wall_texel<4>, wall_texel<5>,
                                               wall_texel<6>, wall_texel<7>, wall_texel<8>, wall_texel<9>, wall_texel<10>, wall_texel<11>};

// With `walls`, twelve textures of 2^walls texels a side in place of the bricks and the band: more than the texture cache holds.
std::vector<Record> boxes(unsigned seed, World& world, bool textured, int walls = 0) {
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
        floor_look.mip_bias = -1;   // sharper: a floor is seen at a grazing angle
    }
    std::vector<Material> own;
    for (int i = 0; walls && i < 12; i++) {
        own.push_back(wall_look);
        own.back().tex = add_texture(world, walls, walls, true, wall_texels[i]);
    }
    std::vector<Record> pb;
    struct V {
        double x, y, z;
    };
    const double near = 1.0, far = 120.0, focal = 560.0;
    const V eye = {0, 7, -6};
    const double pitch = 0.28;   // looking down a little

    auto project = [&](V w, Vertex& out) {
        double x = w.x - eye.x, y = w.y - eye.y, z = w.z - eye.z;
        double yc = y * std::cos(pitch) + z * std::sin(pitch);
        double zc = -y * std::sin(pitch) + z * std::cos(pitch);
        if (zc < near) return false;
        out = {SCREEN_W / 2 + focal * x / zc, SCREEN_H / 2 - focal * yc / zc, far * (zc - near) / (zc * (far - near))};
        out.w = zc;
        return true;
    };
    // `look` and, for a texture, its coordinates at a and how far it goes to b
    // (across) and to d (down), in texels.
    auto quad = [&](V a, V b, V c, V d, int r, int g, int bl, const Material& look = {}, double u0 = 0, double v0 = 0,
                    double du = 0, double dv = 0) {
        // Seen from its front, a b c d go round clockwise on the screen.
        Vertex p[4];
        if (!project(a, p[0]) || !project(b, p[1]) || !project(c, p[2]) || !project(d, p[3])) return;
        // Gouraud, a colour per vertex: the floor fades with distance, a box gets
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
        const Material& wall = !textured ? plain : walls ? own[size_t(n % 12)] : n % 4 == 0 ? band_look : wall_look;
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

// The textured town with what the depth switches are for: a sky drawn first
// without depth write (everything after it is tested as if it were not
// there), marks on the floor without depth write (they do not hide what
// stands on them and is given later), and panels drawn last without depth
// test, over everything, in fog or not.
std::vector<Record> scene_switches(unsigned seed, World& world) {
    Rng rng(seed);
    Material sky, mark, panel, glass;
    sky.depth_write = false;
    mark.depth_write = false;
    panel.depth_func = DEPTH_ALWAYS;
    glass.depth_func = DEPTH_ALWAYS, glass.depth_write = false;
    std::vector<Record> pb;
    // The sky: far, but not at the far end, so that with depth write it would hide the far boxes.
    submit(pb, {0, 0, 0.90, 40, 70, 160}, {SCREEN_W, 0, 0.90, 40, 70, 160}, {SCREEN_W, 300, 0.90, 200, 210, 230}, false, sky);
    submit(pb, {0, 0, 0.90, 40, 70, 160}, {SCREEN_W, 300, 0.90, 200, 210, 230}, {0, 300, 0.90, 200, 210, 230}, false, sky);
    std::vector<Record> town = boxes(seed, world, true);
    // Marks: triangles nearer than anything, given before the town.
    for (int i = 0; i < 40; i++) {
        double cx = uniform(rng, 0, SCREEN_W), cy = uniform(rng, 200, SCREEN_H), size = uniform(rng, 10, 60);
        Material m = mark;
        m.fog = i & 1;
        submit(pb, {cx, cy - size, 0.05, 250, 220, 40}, {cx + size, cy + size, 0.05, 250, 120, 40}, {cx - size, cy + size, 0.05, 200, 60, 40},
               false, m);
    }
    pb.insert(pb.end(), town.begin(), town.end());
    // Panels over everything, far away by their depth: one kind writes its depth, one does not,
    // and they overlap each other.
    for (int i = 0; i < 12; i++) {
        double x = uniform(rng, 0, SCREEN_W - 120), y = uniform(rng, 0, SCREEN_H - 60), z = uniform(rng, 0.3, 0.99);
        Material m = i % 3 == 2 ? glass : panel;
        m.fog = i & 1;
        int c = 80 + 14 * i;
        submit(pb, {x, y, z, double(c), 240, 250 - double(c)}, {x + 120, y, z, double(c), 240, 250 - double(c)},
               {x + 120, y + 60, z, 30, 60, double(c)}, false, m);
        submit(pb, {x, y, z, double(c), 240, 250 - double(c)}, {x + 120, y + 60, z, 30, 60, double(c)}, {x, y + 60, z, 30, 60, double(c)},
               false, m);
    }
    // And ordinary triangles after them, tested against what the panels wrote or did not.
    for (int i = 0; i < 30; i++) {
        double cx = uniform(rng, 0, SCREEN_W), cy = uniform(rng, 0, SCREEN_H), z = uniform(rng, 0.2, 0.99);
        submit(pb, {cx, cy - 40, z, 255, 255, 255}, {cx + 40, cy + 30, z, 255, 0, 255}, {cx - 40, cy + 30, z, 0, 255, 255});
    }
    return pb;
}

std::vector<Record> scene_boxes(unsigned seed, World& world) { return boxes(seed, world, false); }
std::vector<Record> scene_town(unsigned seed, World& world) { return boxes(seed, world, true); }
std::vector<Record> scene_street(unsigned seed, World& world) { return boxes(seed, world, true, seed & 1 ? 6 : 7); }

// The sibling project's demo (its sw/host/raster.py, demo()), at twice
// its size: three lit, textured meshes turning through each other over a
// tiled floor that slides past, a band of arrowheads at the back, all in fog.
// `tick` is the time in sixtieths of a second: a frame for each.
uint16_t crate_texel(int x, int y) {
    const int size = 64;
    int edge = std::min({x, y, size - 1 - x, size - 1 - y});
    bool brace = std::abs(x - y) < size / 12;
    int grain = ((x * 7 + (y / (size / 8)) * 13) % 11) - 5;      // streaks along each plank
    bool gap = y % (size / 8) == 0;
    int level;
    if (edge < size / 10 || brace) {
        level = 150 + 3 * grain;
        gap = edge == size / 10 - 1 || std::abs(x - y) == size / 12 - 1;
    } else {
        level = 200 + 4 * grain;
    }
    if (gap) level = 70;
    return rgb565(std::min(255, level), std::min(255, int(level * 0.72)), int(level * 0.42));
}
uint16_t tiles_texel(int x, int y) {
    const int tile = 16;
    bool joint = x % tile == 0 || y % tile == 0;
    bool dark = (x / tile + y / tile) % 2;
    int speck = ((x * 5 + y * 3) ^ (x * y)) % 7 * 3;
    int level = joint ? 40 : (dark ? 120 : 235) - speck;
    return rgb565(level, level, std::min(255, level + 20));
}
uint16_t stripes_texel(int x, int y) { return ((x + y) * 4 / 64) % 2 ? rgb565(255, 235, 120) : rgb565(230, 60, 40); }
uint16_t frieze_texel(int x, int y) {
    static const int colours[8][3] = {{240, 80, 60}, {250, 170, 50}, {240, 230, 80}, {110, 220, 90},
                                      {70, 200, 220}, {80, 120, 240}, {160, 90, 230}, {230, 90, 180}};
    const int step = 16, height = 16;
    double lean = std::abs(y - (height - 1) / 2.0) * step / height;   // how far the arrowhead's edge is back here
    bool inside = step * 0.15 <= (x % step) + lean && (x % step) + lean < step * 0.7;
    if (y == 0 || y == height - 1) return rgb565(30, 30, 40);
    const int* c = colours[x / step];
    return inside ? rgb565(c[0], c[1], c[2]) : rgb565(225, 225, 215);
}

struct V3 {
    double x, y, z;
};
struct Mesh {
    std::vector<V3> vertices;
    std::vector<std::array<int, 3>> faces;              // outwards: see mesh()
    std::vector<std::array<std::array<double, 2>, 3>> uvs;   // fractions of the texture
};
V3 cross(V3 u, V3 v) { return {u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x}; }
V3 minus(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
double dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

Mesh mesh(std::vector<V3> v, const std::vector<std::array<int, 3>>& faces,
          const std::vector<std::array<std::array<double, 2>, 3>>* uvs = nullptr) {
    Mesh out{v, {}, {}};
    for (size_t n = 0; n < faces.size(); n++) {
        auto [i, j, k] = faces[n];
        V3 a = v[size_t(i)], b = v[size_t(j)], c = v[size_t(k)];
        std::array<std::array<double, 2>, 3> uv = uvs ? (*uvs)[n] : std::array<std::array<double, 2>, 3>{{{0, 1}, {1, 1}, {0.5, 0}}};
        bool outwards = dot(cross(minus(b, a), minus(c, a)), {a.x + b.x + c.x, a.y + b.y + c.y, a.z + b.z + c.z}) > 0;
        out.faces.push_back(outwards ? std::array<int, 3>{i, j, k} : std::array<int, 3>{i, k, j});
        out.uvs.push_back(outwards ? uv : std::array<std::array<double, 2>, 3>{uv[0], uv[2], uv[1]});
    }
    return out;
}
// The faces of a mesh whose faces are all triangles of one edge length.
std::vector<std::array<int, 3>> neighbours(const std::vector<V3>& v) {
    auto dist2 = [&](int a, int b) { V3 d = minus(v[size_t(a)], v[size_t(b)]); return dot(d, d); };
    int n = int(v.size());
    double edge = 1e9;
    for (int a = 0; a < n; a++)
        for (int b = 0; b < n; b++)
            if (a != b) edge = std::min(edge, dist2(a, b));
    auto near = [&](int a, int b) { return std::abs(dist2(a, b) - edge) < 1e-9; };
    std::vector<std::array<int, 3>> out;
    for (int i = 0; i < n; i++)
        for (int j = i + 1; j < n; j++)
            for (int k = j + 1; k < n; k++)
                if (near(i, j) && near(j, k) && near(i, k)) out.push_back({i, j, k});
    return out;
}
Mesh cube() {
    std::vector<V3> v = {{-1, -1, -1}, {1, -1, -1}, {1, 1, -1}, {-1, 1, -1}, {-1, -1, 1}, {1, -1, 1}, {1, 1, 1}, {-1, 1, 1}};
    const int quads[6][4] = {{0, 1, 2, 3}, {4, 5, 6, 7}, {0, 1, 5, 4}, {2, 3, 7, 6}, {1, 2, 6, 5}, {0, 3, 7, 4}};
    std::vector<std::array<int, 3>> faces;
    std::vector<std::array<std::array<double, 2>, 3>> uvs;
    for (auto& q : quads) {
        faces.push_back({q[0], q[1], q[2]});
        faces.push_back({q[0], q[2], q[3]});
        uvs.push_back({{{0, 0}, {1, 0}, {1, 1}}});      // each face shows the whole texture
        uvs.push_back({{{0, 0}, {1, 1}, {0, 1}}});
    }
    return mesh(v, faces, &uvs);
}
Mesh octahedron() {
    std::vector<V3> v = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    return mesh(v, neighbours(v));
}
Mesh icosahedron() {
    const double g = (1 + std::sqrt(5.0)) / 2;
    std::vector<V3> v;
    for (double a : {-1.0, 1.0})
        for (double b : {-g, g}) {
            v.push_back({0, a, b});
            v.push_back({a, b, 0});
            v.push_back({b, 0, a});
        }
    return mesh(v, neighbours(v));
}
V3 rotate(V3 p, double ax, double ay, double az) {
    double x = p.x, y = p.y, z = p.z, t;
    t = y * std::cos(ax) - z * std::sin(ax), z = y * std::sin(ax) + z * std::cos(ax), y = t;
    t = x * std::cos(ay) + z * std::sin(ay), z = -x * std::sin(ay) + z * std::cos(ay), x = t;
    t = x * std::cos(az) - y * std::sin(az), y = x * std::sin(az) + y * std::cos(az), x = t;
    return {x, y, z};
}

std::vector<Record> demo(unsigned tick_number, World& world, bool live) {
    const double tick = tick_number;
    const double NEAR = 1.0, FAR_PLANE = 30.0, FOCAL = 520.0;   // the camera: at the origin, looking along +z
    const V3 LIGHT = {-3.0, 4.0, 1.5};                           // up and to the left, a little in front of the meshes
    const int TEX = 64;
    auto depth_of = [&](double z) { return (1 / NEAR - 1 / z) / (1 / NEAR - 1 / FAR_PLANE); };
    auto distance_at = [&](double depth) { return 1 / (1 / NEAR - depth / 65535 * (1 / NEAR - 1 / FAR_PLANE)); };
    auto project = [&](V3 p) {
        Vertex out{SCREEN_W / 2 + FOCAL * p.x / p.z, SCREEN_H / 2 - FOCAL * p.y / p.z, depth_of(p.z)};
        out.w = p.z;
        return out;
    };

    Material look[5];        // crate, tiles, stripes, floor, frieze
    look[0].tex = add_texture(world, 6, 6, true, crate_texel);
    look[1].tex = add_texture(world, 6, 6, true, tiles_texel);
    look[2].tex = add_texture(world, 6, 6, true, stripes_texel);
    look[3].tex = add_texture(world, 6, 6, true, tiles_texel);
    look[4].tex = add_texture(world, 7, 4, true, frieze_texel);
    for (Material& m : look) m.texture = m.fog = true;
    look[3].mip_bias = -1;   // the floor is seen at a grazing angle: a level sharper
    // Everything fades into the sky's colour from 7.5 units away to 20, where the floor ends.
    world.fog_colour = world.background = rgb565(16, 24, 56);
    for (int n = 0; n < 64; n++)
        world.fog[size_t(n)] = uint8_t(std::lround(255 * std::clamp((distance_at(1024.0 * n) - 7.5) / (20 - 7.5), 0.0, 1.0)));

    if (live) {
        // The crate's texture is no image from the PC but a render target,
        // drawn before the frame (the sibling's draw_live): a turning
        // triangle in three colours on a ground from dark blue to violet.
        // Then the texture's MIP levels, each drawn from the one before:
        // a rectangle in which every pixel's centre is where four texels of
        // that one meet, which with filtering is their mean.
        const Texture tex = look[0].tex;
        const double size = TEX;
        Material paint;
        paint.depth_func = DEPTH_ALWAYS, paint.depth_write = false;
        paint.clip_w = paint.clip_h = TEX;
        Pass first{{}, {tex.base, tex.nu, tex.nv, false}};
        submit(first.records, {0, 0, 0, 10, 20, 70}, {size, 0, 0, 60, 20, 90}, {0, size, 0, 20, 40, 110}, false, paint);
        submit(first.records, {size, 0, 0, 60, 20, 90}, {size, size, 0, 110, 40, 120}, {0, size, 0, 20, 40, 110}, false, paint);
        Vertex turning[3];
        const double colours[3][3] = {{255, 70, 40}, {70, 255, 90}, {70, 130, 255}};
        for (int k = 0; k < 3; k++)
            turning[k] = {size / 2 + 0.45 * size * std::cos(tick * 0.05 + k * 2.0944), size / 2 + 0.45 * size * std::sin(tick * 0.05 + k * 2.0944),
                          0, colours[k][0], colours[k][1], colours[k][2]};
        submit(first.records, turning[0], turning[1], turning[2], false, paint);
        world.before.push_back(first);
        auto mip_passes = [&](const Texture& tex) {
            for (int level = 1; level <= tex.last_level(); level++) {
                int tu = std::max(tex.nu - level, 0), tv = std::max(tex.nv - level, 0);
                Material mip = paint;
                mip.texture = true;
                mip.tex = tex;                 // the texture, and of it the level before
                mip.mip = false, mip.level = level - 1;
                mip.trilinear = mip.dither = false;
                mip.clip_w = 1 << tu, mip.clip_h = 1 << tv;
                const double w = 1 << tu, h = 1 << tv, sw = 1 << tex.nu, sh = 1 << tex.nv;   // u, v in the texture's own texels
                Pass pass{{}, {tex.base + level_start(tex.nu, tex.nv, level), tu, tv, false}};
                Vertex a{0, 0, 0}, b{w, 0, 0}, c{w, h, 0}, d{0, h, 0};
                b.u = sw, c.u = sw, c.v = sh, d.v = sh;
                submit(pass.records, a, b, d, false, mip);
                submit(pass.records, b, c, d, false, mip);
                world.before.push_back(pass);
            }
        };
        mip_passes(tex);
        // And the band at the back, 128 x 16: stripes that lean, moving along.
        const Texture band = look[4].tex;
        Material ink = paint;
        ink.clip_w = 128, ink.clip_h = 16;
        Pass second{{}, {band.base, band.nu, band.nv, false}};
        submit(second.records, {0, 0, 0, 240, 240, 220}, {128, 0, 0, 240, 240, 220}, {128, 16, 0, 200, 200, 230}, false, ink);
        submit(second.records, {0, 0, 0, 240, 240, 220}, {128, 16, 0, 200, 200, 230}, {0, 16, 0, 200, 200, 230}, false, ink);
        for (int k = 0; k < 8; k++) {
            double x = std::fmod(16.0 * k + tick * 0.3, 128.0);
            double r = 60 + 25 * k, g = 250 - 25 * k, bl = (k & 1) ? 230 : 60;
            submit(second.records, {x, 1, 0, r, g, bl}, {x + 9, 8, 0, r, g, bl}, {x, 15, 0, r, g, bl}, false, ink);
        }
        world.before.push_back(second);
        mip_passes(band);
    }

    std::vector<Record> pb;
    // u and v moved by whole textures to around 0, where they are most precise.
    auto triangle = [&](Vertex a, Vertex b, Vertex c, const Material& m) {
        double w = 1 << m.tex.nu, h = 1 << m.tex.nv;
        double du = w * std::floor((std::min({a.u, b.u, c.u}) + std::max({a.u, b.u, c.u})) / 2 / w + 0.5);
        double dv = h * std::floor((std::min({a.v, b.v, c.v}) + std::max({a.v, b.v, c.v})) / 2 / h + 0.5);
        for (Vertex* q : {&a, &b, &c}) q->u -= du, q->v -= dv;
        submit(pb, a, b, c, false, m);
    };

    struct Turning {
        Mesh mesh;
        double light[3], size;
        bool fixed;
        double turn[3];
        bool round;
    };
    const Turning meshes[3] = {{cube(), {255, 250, 240}, 1.25, true, {0.011, 0.017, 0.005}, false},
                               {octahedron(), {255, 255, 255}, 2.2, true, {-0.013, 0.008, 0.019}, false},
                               {icosahedron(), {255, 255, 255}, 0.55, false, {0.03, 0.02, 0.01}, true}};
    for (int n = 0; n < 3; n++) {
        const Turning& t = meshes[n];
        // The small one goes round and through the others.
        V3 centre = t.fixed ? V3{0.0, 0.0, 6.5}
                            : V3{2.6 * std::cos(tick * 0.02), 0.8 * std::sin(tick * 0.031), 6.5 + 2.6 * std::sin(tick * 0.02)};
        std::vector<V3> turned, points;
        for (V3 v : t.mesh.vertices) {
            V3 r = rotate(v, tick * t.turn[0], tick * t.turn[1], tick * t.turn[2]);
            turned.push_back(r);
            points.push_back({t.size * r.x + centre.x, t.size * r.y + centre.y, t.size * r.z + centre.z});
        }
        for (size_t f = 0; f < t.mesh.faces.size(); f++) {
            const auto& face = t.mesh.faces[f];
            V3 a = points[size_t(face[0])], b = points[size_t(face[1])], c = points[size_t(face[2])];
            V3 normal = cross(minus(b, a), minus(c, a));
            if (dot(normal, a) >= 0) continue;        // faces away from the camera
            Vertex p[3];
            for (int i = 0; i < 3; i++) {
                V3 at = points[size_t(face[size_t(i)])];
                V3 nrm = t.round ? turned[size_t(face[size_t(i)])] : normal;
                V3 to_light = minus(LIGHT, at);
                double len = std::sqrt(dot(nrm, nrm)) * std::sqrt(dot(to_light, to_light));
                double level = 0.18 + 0.82 * std::max(0.0, dot(nrm, to_light) / (len > 0 ? len : 1.0));
                p[i] = project(at);
                p[i].r = std::min(255, int(t.light[0] * level));
                p[i].g = std::min(255, int(t.light[1] * level));
                p[i].b = std::min(255, int(t.light[2] * level));
                p[i].u = t.mesh.uvs[f][size_t(i)][0] * TEX;
                p[i].v = t.mesh.uvs[f][size_t(i)][1] * TEX;
            }
            triangle(p[0], p[1], p[2], look[n]);
        }
    }
    {   // The floor: from just below the screen's lower edge into the distance, as wide as the screen shows.
        const double level = -2.6, near = 5.2, far = 20.0, repeat = 4.0, slide = std::fmod(tick * 0.02, repeat);
        auto half = [&](double z) { return 1.05 * z * SCREEN_W / (2 * FOCAL); };
        const V3 vertices[4] = {{-half(near), level, near}, {half(near), level, near}, {half(far), level, far}, {-half(far), level, far}};
        Vertex p[4];
        for (int i = 0; i < 4; i++) {
            p[i] = project(vertices[i]);
            p[i].u = vertices[i].x * TEX / repeat;
            p[i].v = -(vertices[i].z + slide) * TEX / repeat;
        }
        triangle(p[0], p[1], p[2], look[3]);
        triangle(p[0], p[2], p[3], look[3]);
    }
    {   // The band across the back, behind the meshes, sliding along.
        const double far = 9.5, bottom = 2.3, top = 3.25, slide = tick * 0.4;
        const double half = 1.05 * far * SCREEN_W / (2 * FOCAL), texels = 2 * half / (top - bottom) * 16;
        const V3 vertices[4] = {{-half, top, far}, {half, top, far}, {half, bottom, far}, {-half, bottom, far}};
        const double uv[4][2] = {{slide, 0}, {slide + texels, 0}, {slide + texels, 16}, {slide, 16}};
        Vertex p[4];
        for (int i = 0; i < 4; i++) {
            p[i] = project(vertices[i]);
            p[i].u = uv[i][0], p[i].v = uv[i][1];
        }
        triangle(p[0], p[1], p[2], look[4]);
        triangle(p[0], p[2], p[3], look[4]);
    }
    return pb;
}


// A second texture as a second pass (OUT-19): a wall of bricks in perspective, and over it, at the same depth, a light map or a
// detail texture; the lower half in fog, on both. Below, every shade from left to right over every shade from top to
// bottom, for modulate, modulate 2x and add signed: what is cut off at 0 and at 255. At the bottom heaps of
// small triangles on the same pixels, with all six functions one right behind the other.
std::vector<Record> scene_overlays(unsigned seed, World& world) {
    Rng rng(seed);
    world.fog_colour = rgb565(120, 140, 170);
    for (int i = 0; i < 64; i++) world.fog[size_t(i)] = uint8_t(std::min(255, i * 5));
    Texture brick = add_texture(world, 6, 6, true, [](int u, int v) {
        return v % 16 < 2 || (u + (v / 16 % 2) * 16) % 32 < 2 ? rgb565(220, 220, 210) : rgb565(150 + u, 80 + v % 5 * 6, 60 + v);
    });
    Texture light = add_texture(world, 4, 4, false, [](int u, int v) {
        int d = (2 * u - 15) * (2 * u - 15) + (2 * v - 11) * (2 * v - 11), c = std::max(20, 255 - d * 2 / 3);
        return rgb565(c, c * 15 / 16, c * 3 / 4);
    });
    Texture grain = add_texture(world, 5, 5, true, [](int u, int v) {
        int c = 128 + int((uint32_t(u * 37 + v * 101 + u * v * 7) * 2654435761u >> 26) % 64) * 3 - 96;
        return rgb565(c, c, c);
    });
    std::vector<Record> pb;
    const int functions[3] = {BLEND_MODULATE, BLEND_MODULATE2, BLEND_SIGNED};
    for (int row = 0; row < 2; row++)
        for (int n = 0; n < 6; n++) {
            double x0 = 8 + 105 * n, y0 = 6 + 112 * row, near = 1, far = 1.6 + 0.3 * (n % 3), z0 = 0.3 + 0.05 * n, z1 = z0 + 0.2;
            Material wall;
            wall.texture = true, wall.tex = brick, wall.trilinear = n % 2, wall.fog = row == 1;
            Material on = wall;
            on.tex = n >= 3 ? grain : light, on.mip = n >= 3, on.trilinear = n == 4, on.wrap_u = on.wrap_v = n >= 3 ? WRAP_REPEAT : WRAP_CLAMP;
            on.blend = functions[(n + int(seed) - 1) % 3], on.depth_func = DEPTH_EQUAL, on.depth_write = false, on.dither = n != 5;
            auto quad = [&](double side, bool over, const Material& m) {
                Vertex a{x0, y0, z0, 255, 255, 255, 0, 0, near}, b{x0 + 97, y0 + 12, z1, 255, 255, 255, side, 0, far};
                Vertex c{x0 + 97, y0 + 92, z1, 255, 255, 255, side, side, far}, d{x0, y0 + 104, z0, 255, 255, 255, 0, side, near};
                submit(pb, a, b, c, over, m), submit(pb, a, c, d, over, m);
            };
            quad(96, false, wall), quad(n >= 3 ? 200 : 16, true, on);
        }
    for (int n = 0; n < 3; n++) {
        double x = 8 + 210 * n, y = 236, w = 200, h = 140;
        Material plain, over;
        plain.dither = over.dither = n == 2;
        over.blend = functions[n], over.depth_write = false;
        submit(pb, {x, y, 0.5, 0, 0, 255}, {x + w, y, 0.5, 0, 0, 255}, {x + w, y + h, 0.5, 255, 255, 0}, false, plain);
        submit(pb, {x, y, 0.5, 0, 0, 255}, {x + w, y + h, 0.5, 255, 255, 0}, {x, y + h, 0.5, 255, 255, 0}, false, plain);
        submit(pb, {x, y, 0.4, 0, 255, 0}, {x + w, y, 0.4, 255, 0, 255}, {x + w, y + h, 0.4, 255, 0, 255}, true, over);
        submit(pb, {x, y, 0.4, 0, 255, 0}, {x + w, y + h, 0.4, 255, 0, 255}, {x, y + h, 0.4, 0, 255, 0}, true, over);
    }
    for (int heap = 0; heap < 30; heap++) {
        double x = 20.5 + 20 * heap, y = 400.5 + 9 * (heap % 6), big = 0.7 + heap % 5;
        for (int n = 0; n < 18; n++) {
            Material m;
            m.blend = heap < 20 ? (n + heap) % 6 : 4 + n % 2, m.alpha = 40 + 12 * n, m.depth_write = n % 4 == 0, m.dither = n % 3 == 0;
            m.alpha_ref = heap % 5 == 4 ? 140 : 0;
            double z = 0.4 - 0.001 * n, r = rng() % 256, g = rng() % 256, b = rng() % 256;
            submit(pb, {x - big, y - big, z, r, g, b}, {x + big, y - big, z, g, b, r}, {x, y + big, z, b, r, g}, true, m);
        }
    }
    return pb;
}
std::vector<Record> scene_demo(unsigned tick, World& world) { return demo(tick, world, false); }
std::vector<Record> scene_live(unsigned tick, World& world) { return demo(tick, world, true); }

}  // namespace

const std::vector<Scene>& scenes() {
    static const std::vector<Scene> all = {
        {"boxes", "220 boxes on a floor in perspective, far sides left out", scene_boxes},
        {"town", "the same with textures in perspective, filtered, from their MIP levels; fog; dithering", scene_town},
        {"street", "the town with twelve wall textures, more than the texture cache holds: 64 x 64, with an even seed 128 x 128", scene_street},
        {"halls", "a level of corridors with a light map on every surface, packed as GLQuake does; the seed says from where (1 to 8), +10 without light maps, +20 bilinear", scene_halls},
        {"stroll", "a walk through the level of halls with a head that bobs and looks around, in a closed loop; the seed is the frame, in 60ths of a second", scene_stroll, true},
        {"lagoon", "a jungle island with a ruined temple: what the renderer can do to a pixel, 600 frames in a closed loop, for show and to be timed; the seed is the frame, +1000 to +7000 with something left out", scene_lagoon, true},
        {"random", "1,500 triangles up to 120 pixels across, anywhere", scene_random},
        {"small", "4,000 triangles up to 24 pixels across", scene_small},
        {"mesh", "4,050 triangles of one surface that share 2,116 vertices, a colour at each", scene_mesh},
        {"fine", "the mesh on 150 x 150 pixels: triangles a pixel or two across", scene_fine},
        {"large", "300 triangles up to 600 pixels across", scene_large},
        {"looks", "48 textured squares, a material each", scene_looks},
        {"empty", "no triangle: the background everywhere", scene_empty},
        {"blocks", "layers at equal depth and triangles without depth test under a layer in between: for the walk by blocks", scene_blocks},
        {"decals", "posters on a wall by the depth bias, and every depth function", scene_decals},
        {"wraps", "textures beyond their sides: repeated, their edge going on, mirrored", scene_wraps},
        {"levels", "strips of floor with every setting of the MIP switches, on textures with levels and without", scene_levels},
        {"glass", "translucent triangles: replacing, added, blended by an alpha, modulated", scene_glass},
        {"overlays", "light maps and detail textures as a second pass: modulate, modulate 2x, added signed", scene_overlays},
        {"pairs", "two textures at each pixel, in every combination; from seed 5 on with small translucent triangles over them", scene_pairs},
        {"combines", "vertex colour and alpha with one texture and two, in every combination; an odd seed: also the vertex colour last; from 5 on with translucent triangles", scene_combines},
        {"fades", "what vertex alpha and the colour combine modes are for: smoke, mixed ground, logos on paint, cut-outs", scene_fades},
        {"corners", "a floor, a wall and a pane with vertex colours in perspective, and beside them the same linear", scene_corners},
        {"tilts", "vertex colour and alpha in perspective, in every combination, at every angle", scene_tilts},
        {"sprites", "textures with alpha: 1555 and 4444, filtered, with every way to blend", scene_sprites},
        {"leaves", "textures with holes by the alpha test, in any order, with everything else among them", scene_leaves},
        {"forest", "leaves over leaves over a ground, for timing; the seed says how many and in which order", scene_forest},
        {"plain", "two triangles of one flat colour over the whole screen", scene_plain},
        {"sheet", "one layer of triangles over the whole screen, every pixel once", scene_sheet},
        {"layers", "four such layers through each other", scene_layers},
        {"switches", "the town under a sky without depth write, marks, and panels without depth test", scene_switches},
        {"demo", "the sibling project's demo at 640x480: textured meshes turning over a floor, in fog; the seed is the frame",
         scene_demo},
        {"live", "the demo with an image on the crate that is drawn into its texture before every frame, its MIP levels too",
         scene_live},
    };
    return all;
}

const Scene* find_scene(const std::string& name) {
    for (const Scene& s : scenes())
        if (s.name == name) return &s;
    return nullptr;
}

}  // namespace pvr
