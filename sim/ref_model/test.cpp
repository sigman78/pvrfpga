// The reference model's own checks: `pvr_ref test`.
//
//  1. Which pixels a record covers, against the plain statement worked out
//     another way (a sample point moved off the centre by next to nothing,
//     to the right and, by far less, down: a centre on a left or top edge
//     lands inside, one on a right or bottom edge outside).
//  2. Depth from a record against the plane through the vertices.
//  3. A sheet of triangles covers every pixel exactly once.
//  4. A triangle clipped to the screen draws the unclipped triangle's pixels.
//  5. The passes draw every scene as immediate mode does, and their memories
//     hold what immediate mode's depth buffer holds.
#include <cmath>
#include <cstdio>
#include <fstream>
#include <random>
#include <sstream>
#include <string>

#include "pipeline.hpp"
#include "pixel.hpp"
#include "scenes.hpp"
#include "setup.hpp"

namespace {

using namespace pvr;

int failures = 0;

#define CHECK(cond, ...)                                  \
    do {                                                  \
        if (!(cond)) {                                    \
            if (failures++ < 10) {                        \
                std::printf("FAILED %s: ", #cond);        \
                std::printf(__VA_ARGS__);                 \
                std::printf("\n");                        \
            }                                             \
        }                                                 \
    } while (0)

bool covers(const Record& r, int x, int y) {
    if (x < r.xmin() || x > r.xmax() || y < r.ymin() || y > r.ymax()) return false;
    for (int i = 0; i < 3; i++)
        if (int64_t(r.e0(i)) + int64_t(16 * r.a(i)) * x + int64_t(16 * r.b(i)) * y < 0) return false;
    return true;
}

// The plain statement. Coordinates are scaled by 2^34; the sample is the
// pixel's centre plus 2^17 to the right and 1 down.
bool plainly_inside(FixedVertex c0, FixedVertex c1, FixedVertex c2, int x, int y) {
    __extension__ typedef __int128 Wide;
    const Wide scale = Wide(1) << 34;
    Wide sx = Wide(16 * x + 8) * scale + (Wide(1) << 17), sy = Wide(16 * y + 8) * scale + 1;
    auto side = [&](FixedVertex p, FixedVertex q) {
        return Wide(q.x - p.x) * (sy - Wide(p.y) * scale) - Wide(q.y - p.y) * (sx - Wide(p.x) * scale);
    };
    Wide a = side(c0, c1), b = side(c1, c2), c = side(c2, c0);
    return (a > 0 && b > 0 && c > 0) || (a < 0 && b < 0 && c < 0);
}

void test_coverage() {
    std::mt19937 rng(11);
    long pixels = 0, inside = 0;
    for (int n = 0; n < 40000; n++) {
        // Vertices near each other, at one of three kinds of position: anywhere,
        // on half pixels (so that edges go through centres), on whole pixels.
        int grain = (n % 3 == 0) ? 1 : (n % 3 == 1) ? 8 : 16;
        int span = 16 * (2 + int(rng() % 40));
        int ox = int(rng() % (16 * 600)), oy = int(rng() % (16 * 440));
        FixedVertex c[3];
        for (auto& p : c) {
            p.x = (ox + int(rng() % span)) / grain * grain;
            p.y = (oy + int(rng() % span)) / grain * grain;
            p.z = 1 + int(rng() % 65534);
        }
        auto r = setup(c[0], c[1], c[2]);
        int x0 = ox / 16 - 1, x1 = (ox + span) / 16 + 1, y0 = oy / 16 - 1, y1 = (oy + span) / 16 + 1;
        for (int y = std::max(y0, 0); y <= std::min(y1, SCREEN_H - 1); y++) {
            for (int x = std::max(x0, 0); x <= std::min(x1, SCREEN_W - 1); x++) {
                bool want = plainly_inside(c[0], c[1], c[2], x, y);
                bool got = r && covers(*r, x, y);
                pixels++;
                inside += want;
                CHECK(got == want, "triangle %d (%d,%d) (%d,%d) (%d,%d) pixel %d,%d: record says %d, plainly %d", n,
                      c[0].x, c[0].y, c[1].x, c[1].y, c[2].x, c[2].y, x, y, got, want);
            }
        }
    }
    std::printf("coverage: %ld pixels looked at, %ld inside\n", pixels, inside);
}

void test_depth() {
    std::mt19937 rng(12);
    long looked = 0;
    double worst = 0, worst_colour = 0;
    for (int n = 0; n < 20000; n++) {
        FixedVertex c[3];
        int ox = int(rng() % (16 * 500)), oy = int(rng() % (16 * 380));
        for (auto& p : c)
            p = {ox + int(rng() % 1600), oy + int(rng() % 1600), 1 + int(rng() % 65534), int(rng() % 256),
                 (rng() & 1) ? 255 : 0, int(rng() % 256)};
        auto r = setup(c[0], c[1], c[2]);
        if (!r) continue;
        // The plane, in floating point, from the vertices as given.
        double area = double(c[1].x - c[0].x) * (c[2].y - c[0].y) - double(c[2].x - c[0].x) * (c[1].y - c[0].y);
        if (std::fabs(area) < 16 * 16 * 4) continue;   // thinner than a pixel or so: nothing promised
        double zx = (double(c[1].z - c[0].z) * (c[2].y - c[0].y) - double(c[2].z - c[0].z) * (c[1].y - c[0].y)) / area;
        double zy = (double(c[2].z - c[0].z) * (c[1].x - c[0].x) - double(c[1].z - c[0].z) * (c[2].x - c[0].x)) / area;
        for (int y = r->ymin(); y <= r->ymax(); y++) {
            for (int x = r->xmin(); x <= r->xmax(); x++) {
                if (!covers(*r, x, y)) continue;
                double want = c[0].z + zx * (16 * x + 8 - c[0].x) + zy * (16 * y + 8 - c[0].y);
                int got = int((r->z0() + r->dzdx() * uint32_t(x) + r->dzdy() * uint32_t(y)) >> 16);
                looked++;
                worst = std::max(worst, std::fabs(got - want));
                CHECK(std::fabs(got - want) <= 0.52, "triangle %d pixel %d,%d: depth %d, plane says %.3f", n, x, y, got, want);
                // Colour the same way; a value the plane puts a fraction
                // outside 0 .. 255 is clamped to the end.
                const int vertex[3][3] = {{c[0].r, c[0].g, c[0].b}, {c[1].r, c[1].g, c[1].b}, {c[2].r, c[2].g, c[2].b}};
                for (int k = 0; k < 3; k++) {
                    double d1 = vertex[1][k] - vertex[0][k], d2 = vertex[2][k] - vertex[0][k];
                    double cx = (d1 * (c[2].y - c[0].y) - d2 * (c[1].y - c[0].y)) / area;
                    double cy = (d2 * (c[1].x - c[0].x) - d1 * (c[2].x - c[0].x)) / area;
                    double wantc = vertex[0][k] + cx * (16 * x + 8 - c[0].x) + cy * (16 * y + 8 - c[0].y);
                    int gotc = Record::channel(r->shade[3 * k] + r->shade[3 * k + 1] * uint32_t(x) + r->shade[3 * k + 2] * uint32_t(y));
                    worst_colour = std::max(worst_colour, std::fabs(gotc - wantc));
                    CHECK(std::fabs(gotc - wantc) <= 0.52 && gotc >= 0 && gotc <= 255,
                          "triangle %d pixel %d,%d colour %d: %d, plane says %.3f", n, x, y, k, gotc, wantc);
                }
            }
        }
    }
    std::printf("depth and colour: %ld pixels looked at, furthest from the plane %.3f and %.3f\n", looked, worst, worst_colour);
}

void test_sheet() {
    for (unsigned seed = 1; seed <= 5; seed++) {
        World world;
        auto pb = find_scene("sheet")->make(seed, world);
        std::vector<int> times(SCREEN_W * SCREEN_H);
        for (const Record& r : pb)
            for (int y = r.ymin(); y <= r.ymax(); y++)
                for (int x = r.xmin(); x <= r.xmax(); x++) times[y * SCREEN_W + x] += covers(r, x, y);
        for (int i = 0; i < SCREEN_W * SCREEN_H; i++)
            CHECK(times[i] == 1, "sheet %u: pixel %d,%d is in %d triangles", seed, i % SCREEN_W, i / SCREEN_W, times[i]);
    }
    std::printf("sheet: every pixel in exactly one triangle, 5 sheets\n");
}

// A triangle that hangs over the screen is clipped to it before it is rounded, so
// the clipped edges get new vertices on the screen's sides, a 32nd of a pixel off
// at most. What is drawn is then the uncut triangle's pixels but for those
// whose centre is within that 32nd of a clipped edge: an edge is at most 800
// pixels long on the screen, so 25 pixels an edge at the very most. Depth is
// clipped along with the vertices and rounded once more at the new ones: it stays
// within one unit, and a 16th of a pixel's worth of its slope, of the uncut
// triangle's plane.
void test_clip() {
    std::mt19937 rng(13);
    long inside = 0, differ = 0, pieces = 0, depths = 0;
    for (int n = 0; n < 400; n++) {
        FixedVertex c[3];
        double z[3];
        for (int i = 0; i < 3; i++) {
            c[i] = {int(rng() % (16 * 2400)) - 16 * 900, int(rng() % (16 * 2400)) - 16 * 900, 0};
            z[i] = 0.2 + 0.6 * (rng() % 1000) / 1000.0;
        }
        std::vector<Record> pb;
        // Red goes with the depth (0.2 .. 0.8 becomes 51 .. 204), so one
        // plane serves to check both.
        pieces += submit(pb, {c[0].x / 16.0, c[0].y / 16.0, z[0], 255 * z[0]}, {c[1].x / 16.0, c[1].y / 16.0, z[1], 255 * z[1]},
                         {c[2].x / 16.0, c[2].y / 16.0, z[2], 255 * z[2]});
        // The uncut triangle's depth plane, a step for a sixteenth of a pixel.
        double area = double(c[1].x - c[0].x) * (c[2].y - c[0].y) - double(c[2].x - c[0].x) * (c[1].y - c[0].y);
        double d0 = 1 + z[0] * 65533, d1 = (z[1] - z[0]) * 65533, d2 = (z[2] - z[0]) * 65533;
        double zx = (d1 * (c[2].y - c[0].y) - d2 * (c[1].y - c[0].y)) / area;
        double zy = (d2 * (c[1].x - c[0].x) - d1 * (c[2].x - c[0].x)) / area;
        bool thin = std::fabs(area) < 256.0 * 4000;   // nothing promised
        for (const Record& r : pb) {
            if (thin) break;
            for (int y = r.ymin(); y <= r.ymax(); y += 3) {
                for (int x = r.xmin(); x <= r.xmax(); x += 3) {
                    if (!covers(r, x, y)) continue;
                    double want = d0 + zx * (16 * x + 8 - c[0].x) + zy * (16 * y + 8 - c[0].y);
                    int got = int((r.z0() + r.dzdx() * uint32_t(x) + r.dzdy() * uint32_t(y)) >> 16);
                    depths++;
                    CHECK(std::fabs(got - want) <= 1.5 + std::fabs(zx) + std::fabs(zy),
                          "clip %d pixel %d,%d: depth %d, the uncut plane says %.2f", n, x, y, got, want);
                    double want_red = (want - 1) * 255 / 65533;
                    int red = Record::channel(r.shade[0] + r.shade[1] * uint32_t(x) + r.shade[2] * uint32_t(y));
                    CHECK(std::fabs(red - want_red) <= 1.5 + (std::fabs(zx) + std::fabs(zy)) * 255 / 65533,
                          "clip %d pixel %d,%d: red %d, the uncut plane says %.2f", n, x, y, red, want_red);
                }
            }
        }
        std::vector<uint8_t> times(SCREEN_W * SCREEN_H);
        for (const Record& r : pb)
            for (int y = r.ymin(); y <= r.ymax(); y++)
                for (int x = r.xmin(); x <= r.xmax(); x++) times[y * SCREEN_W + x] += covers(r, x, y);
        long here = 0;
        for (int y = 0; y < SCREEN_H; y++) {
            for (int x = 0; x < SCREEN_W; x++) {
                bool want = plainly_inside(c[0], c[1], c[2], x, y);
                int got = times[y * SCREEN_W + x];
                CHECK(got <= 1, "clip %d: pixel %d,%d drawn %d times", n, x, y, got);
                inside += want;
                here += (got != 0) != want;
            }
        }
        CHECK(here <= 75, "clip %d: %ld pixels differ from the uncut triangle", n, here);
        differ += here;
    }
    std::printf("clip: 400 triangles over the screen's sides, %ld pieces, %ld pixels inside, %ld differ; %ld depths\n", pieces,
                inside, differ, depths);
}

// The per-pixel arithmetic against what the Voodoo-class project's model
// gives (golden/pixel_vectors.txt; scripts/pixel_vectors.py says what the
// lines are).
void test_pixel(const std::string& golden) {
    std::ifstream in(golden);
    CHECK(in.good(), "cannot read %s", golden.c_str());
    auto memory_word = [](uint32_t a) { return uint16_t(((a * 0x9E37 + 0x1234) ^ (a >> 5)) & 0xFFFF); };
    auto fog_table = [](int k) {
        FogTable t;
        for (int i = 0; i < 64; i++) t[i] = uint8_t(k == 0 ? 0 : k == 1 ? 255 : k == 2 ? 4 * i : k == 3 ? i * i : i * 73 + 19);
        return t;
    };
    World whole;   // for the whole pixels: the memory as the script has it
    whole.mem.resize(0x30000 + 90000);
    for (size_t a = 0; a < whole.mem.size(); a++) whole.mem[a] = memory_word(uint32_t(a));
    std::string line;
    long lines = 0;
    while (std::getline(in, line)) {
        std::istringstream ls(line);
        char kind;
        long long v[20] = {};
        ls >> kind;
        for (int i = 0; i < 20 && ls >> v[i]; i++) {}
        lines++;
        const char* text = line.c_str();
        if (kind == 'E') {
            Rgb c = expand565(uint16_t(v[0]));
            CHECK(c.r == v[1] && c.g == v[2] && c.b == v[3], "%s: %d %d %d", text, c.r, c.g, c.b);
        } else if (kind == 'D') {
            int w = to565({int(v[0]), int(v[1]), int(v[2])}, int(v[3]), int(v[4]), v[5] != 0);
            CHECK(w == v[6], "%s: %d", text, w);
        } else if (kind == 'F') {
            int w = fog_weight(fog_table(int(v[0])), int(v[1]));
            CHECK(w == v[2], "%s: %d", text, w);
        } else if (kind == 'P') {
            TexCoord p = perspective(uint32_t(v[0]), uint32_t(v[1]), uint32_t(v[2]));
            CHECK(p.u == v[3] && p.v == v[4], "%s: %d %d", text, p.u, p.v);
        } else if (kind == 'L') {
            Levels l = mip_levels(uint32_t(v[0]), uint16_t(v[1]), int(v[2]));
            int one = mip_level(uint32_t(v[0]), uint16_t(v[1]), int(v[2]));
            CHECK(l.own == v[3] && l.next == v[4] && l.frac == v[5] && one == v[6], "%s: %d %d %d %d", text, l.own, l.next,
                  l.frac, one);
        } else if (kind == 'T') {
            Texture tex{0x4C0, int(v[0]), int(v[1]), v[2] != 0};
            Rgb c = texel(tex, v[4] != 0, int(v[5]), int(v[6]), int(v[3]), memory_word);
            CHECK(c.r == v[7] && c.g == v[8] && c.b == v[9], "%s: %d %d %d", text, c.r, c.g, c.b);
        } else if (kind == 'X') {
            // That model's mode bits: 8 dithering, 16 texture, 32 filtered,
            // 128 MIP levels, 512 fog, 1024 trilinear.
            Record r{};
            int mode = int(v[0]);
            r.shade[18] = (uint32_t(v[4]) & 0xFFFF) | uint32_t(mode >> 4 & 1) << 16 | uint32_t(mode >> 5 & 1) << 17 |
                      uint32_t(mode >> 7 & 1) << 18 | uint32_t(mode >> 10 & 1) << 19 | uint32_t(mode >> 9 & 1) << 20 |
                      uint32_t(mode >> 3 & 1) << 21 | uint32_t(v[3]) << 22;
            r.shade[19] = uint32_t(v[17]) | uint32_t(v[1]) << 24 | uint32_t(v[2]) << 28;
            whole.fog = fog_table(int(v[5]));
            whole.fog_colour = uint16_t(v[6]);
            uint32_t value[Record::PLANES] = {uint32_t(v[10]) << 16 | 0x1234, uint32_t(v[11]) << 16 | 0xFEDC, uint32_t(v[12]) << 16,
                                              uint32_t(v[13]), uint32_t(v[14]), uint32_t(v[15])};
            int w = shade_pixel(r, value, int(v[9]), int(v[7]), int(v[8]), whole);
            CHECK(w == v[16], "%s: %d", text, w);
        } else {
            CHECK(false, "a line of an unknown kind: %s", text);
        }
    }
    CHECK(lines > 10000, "only %ld lines in %s", lines, golden.c_str());
    std::printf("pixel: %ld cases as the Voodoo-class model has them\n", lines);
}

// A pixel's texture coordinates, from the record, against the plain
// statement: u / w, v / w and 1 / w change evenly across the screen, and u is
// the first divided by the last. And which of the texture's MIP levels:
// a texture drawn at 1, 2, 4 texels a pixel takes level 0, 1, 2.
void test_texture() {
    std::mt19937 rng(14);
    long looked = 0;
    int worst = 0;
    double worst_clip = -100;
    Material look;
    look.texture = true;
    look.tex = {64, 8, 8, true};
    for (int n = 0; n < 6000; n++) {
        FixedVertex c[3];
        int ox = int(rng() % (16 * 500)), oy = int(rng() % (16 * 380));
        for (auto& p : c) {
            p = {ox + int(rng() % 1600), oy + int(rng() % 1600), 1 + int(rng() % 65534)};
            double u = int(rng() % 2000) - 1000, v = int(rng() % 2000) - 1000, w = 1 + (rng() % 4900) / 100.0;
            if (n % 4 == 0) w = 1;   // no perspective
            p.uw = u / w, p.vw = v / w, p.iw = 1 / w;
        }
        auto r = setup(c[0], c[1], c[2], false, look);
        if (!r) continue;
        double area = double(c[1].x - c[0].x) * (c[2].y - c[0].y) - double(c[2].x - c[0].x) * (c[1].y - c[0].y);
        if (std::fabs(area) < 256.0 * 200) continue;
        auto at = [&](double FixedVertex::*attr, int x, int y) {   // the plane through the vertices' values, at a pixel
            double d1 = c[1].*attr - c[0].*attr, d2 = c[2].*attr - c[0].*attr;
            double sx = (d1 * (c[2].y - c[0].y) - d2 * (c[1].y - c[0].y)) / area;
            double sy = (d2 * (c[1].x - c[0].x) - d1 * (c[2].x - c[0].x)) / area;
            return c[0].*attr + sx * (16 * x + 8 - c[0].x) + sy * (16 * y + 8 - c[0].y);
        };
        for (int y = r->ymin(); y <= r->ymax(); y += 2) {
            for (int x = r->xmin(); x <= r->xmax(); x += 2) {
                if (!covers(*r, x, y)) continue;
                double iw = at(&FixedVertex::iw, x, y);
                double want[2] = {at(&FixedVertex::uw, x, y) / iw * 16, at(&FixedVertex::vw, x, y) / iw * 16};   // sixteenths
                uint32_t val[3];
                for (int i = 0; i < 3; i++) val[i] = r->shade[9 + 3 * i] + r->shade[10 + 3 * i] * uint32_t(x) + r->shade[11 + 3 * i] * uint32_t(y);
                TexCoord p = perspective(val[0], val[1], val[2]);
                const int got[2] = {p.u, p.v};
                for (int k = 0; k < 2; k++) {
                    int off = (got[k] - int(std::floor(want[k]))) & 0xFFF;   // 12 bits: the texture repeats
                    if (off > 2048) off -= 4096;
                    worst = std::max(worst, std::abs(off));
                    CHECK(std::abs(off) <= 3, "texture %d pixel %d,%d: %c is %d sixteenths, plainly %.2f", n, x, y, "uv"[k], got[k],
                          want[k]);
                }
                looked++;
            }
        }
    }
    // Clipped by the screen's sides: the pieces show the texture where the
    // uncut triangle would. (Vertices of pieces are rounded to sixteenths of
    // a pixel, which moves the texture by that much of its step.)
    long clipped = 0;
    for (int n = 0; n < 300; n++) {
        Vertex p[3];
        for (auto& q : p) {
            q.x = int(rng() % 1600) - 480, q.y = int(rng() % 1200) - 360, q.z = 0.5;
            q.u = int(rng() % 600) - 300, q.v = int(rng() % 600) - 300, q.w = 1 + (rng() % 700) / 100.0;
        }
        double area = (p[1].x - p[0].x) * (p[2].y - p[0].y) - (p[2].x - p[0].x) * (p[1].y - p[0].y);
        if (std::fabs(area) < 40000) continue;
        auto at = [&](int k, double x, double y) {   // k: 0 u / w, 1 v / w, 2 1 / w
            auto val = [&](const Vertex& q) { return k == 0 ? q.u / q.w : k == 1 ? q.v / q.w : 1 / q.w; };
            double d1 = val(p[1]) - val(p[0]), d2 = val(p[2]) - val(p[0]);
            double sx = (d1 * (p[2].y - p[0].y) - d2 * (p[1].y - p[0].y)) / area;
            double sy = (d2 * (p[1].x - p[0].x) - d1 * (p[2].x - p[0].x)) / area;
            return val(p[0]) + sx * (x + 0.5 - p[0].x) + sy * (y + 0.5 - p[0].y);
        };
        std::vector<Record> pb;
        submit(pb, p[0], p[1], p[2], false, look);
        for (const Record& r : pb) {
            if ((r.xmax() - r.xmin()) * (r.ymax() - r.ymin()) < 400) continue;   // slivers: nothing promised
            for (int y = r.ymin(); y <= r.ymax(); y += 5) {
                for (int x = r.xmin(); x <= r.xmax(); x += 5) {
                    if (!covers(r, x, y)) continue;
                    uint32_t val[3];
                    for (int i = 0; i < 3; i++) val[i] = r.shade[9 + 3 * i] + r.shade[10 + 3 * i] * uint32_t(x) + r.shade[11 + 3 * i] * uint32_t(y);
                    TexCoord tp = perspective(val[0], val[1], val[2]);
                    const int got[2] = {tp.u, tp.v};
                    for (int k = 0; k < 2; k++) {
                        auto plain = [&](double px, double py) { return at(k, px, py) / at(2, px, py) * 16; };
                        double want = plain(x, y);
                        double step = std::fabs(plain(x + 1, y) - want) + std::fabs(plain(x, y + 1) - want);
                        int off = (got[k] - int(std::floor(want))) & 0xFFF;
                        if (off > 2048) off -= 4096;
                        worst_clip = std::max(worst_clip, std::abs(off) - step / 4);
                        CHECK(std::abs(off) <= 4 + step / 4, "clipped texture %d pixel %d,%d: %c is %d sixteenths, plainly %.2f", n, x, y,
                              "uv"[k], got[k], want);
                    }
                    clipped++;
                }
            }
        }
    }
    CHECK(clipped > 20000, "only %ld pixels of clipped textures looked at", clipped);
    std::printf("texture clipped by the screen: %ld pixels looked at, worst %.1f sixteenths past a quarter step\n", clipped, worst_clip);
    for (int texels = 1; texels <= 8; texels *= 2) {
        for (double w : {1.0, 7.0}) {
            FixedVertex c[3] = {{160, 160, 100}, {16 * 300, 160, 100}, {160, 16 * 300, 100}};
            double uv[3][2] = {{0, 0}, {290.0 * texels, 0}, {0, 290.0 * texels}};
            for (int i = 0; i < 3; i++) c[i].uw = uv[i][0] / w, c[i].vw = uv[i][1] / w, c[i].iw = 1 / w;
            auto r = setup(c[0], c[1], c[2], false, look);
            uint32_t q = r->shade[15] + r->shade[16] * 100u + r->shade[17] * 100u;
            int level = mip_level(q, r->lod_base(), 8), want = texels == 1 ? 0 : texels == 2 ? 1 : texels == 4 ? 2 : 3;
            CHECK(level == want, "%d texels a pixel at distance %.0f: level %d", texels, w, level);
        }
    }
    std::printf("texture: %ld pixels looked at, furthest from the exact coordinates %d sixteenths of a texel\n", looked, worst);
}

void test_passes() {
    for (const Scene& scene : scenes()) {
        for (unsigned seed = 1; seed <= 3; seed++) {
            World world;
            world.background = 0x0841;
            auto pb = scene.make(seed, world);
            CHECK(!pb.empty() && pb.size() <= size_t(MAX_TRIANGLES), "%s: %zu triangles", scene.name.c_str(), pb.size());
            Stats s;
            Frame a = render(pb, world, &s), b = immediate(pb, world);
            long differ = 0;
            for (size_t i = 0; i < a.size(); i++) differ += a[i] != b[i];
            CHECK(differ == 0, "%s seed %u: %ld pixels differ between the passes and immediate mode", scene.name.c_str(),
                  seed, differ);
            CHECK(s.hsr.pixels_inside >= uint64_t(SCREEN_W * SCREEN_H) - s.pixels_background, "%s: counters", scene.name.c_str());
        }
    }
    std::printf("passes: %zu scenes, 3 seeds each, the same image as immediate mode\n", scenes().size());
}

}  // namespace

int run_tests(const std::string& golden) {
    test_pixel(golden);
    test_coverage();
    test_depth();
    test_sheet();
    test_clip();
    test_texture();
    test_passes();
    std::printf(failures ? "%d FAILED\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
