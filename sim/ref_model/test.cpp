// The reference model's own checks: `pvr_ref test`.
//
//  1. Which pixels a record covers, against the plain statement worked out
//     another way (a sample point moved off the centre by next to nothing,
//     to the right and, by far less, down: a centre on a left or top edge
//     lands inside, one on a right or bottom edge outside).
//  2. Depth from a record against the plane through the corners.
//  3. A sheet of triangles covers every pixel exactly once.
//  4. A triangle cut to the screen draws the uncut triangle's pixels.
//  5. The passes draw every scene as the plain way does, and their memories
//     hold what the plain way's depth buffer holds.
#include <cmath>
#include <cstdio>
#include <random>

#include "pipeline.hpp"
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
bool plainly_inside(Corner c0, Corner c1, Corner c2, int x, int y) {
    __extension__ typedef __int128 Wide;
    const Wide scale = Wide(1) << 34;
    Wide sx = Wide(16 * x + 8) * scale + (Wide(1) << 17), sy = Wide(16 * y + 8) * scale + 1;
    auto side = [&](Corner p, Corner q) {
        return Wide(q.x - p.x) * (sy - Wide(p.y) * scale) - Wide(q.y - p.y) * (sx - Wide(p.x) * scale);
    };
    Wide a = side(c0, c1), b = side(c1, c2), c = side(c2, c0);
    return (a > 0 && b > 0 && c > 0) || (a < 0 && b < 0 && c < 0);
}

void test_coverage() {
    std::mt19937 rng(11);
    long pixels = 0, inside = 0;
    for (int n = 0; n < 40000; n++) {
        // Corners near each other, at one of three kinds of place: anywhere,
        // on half pixels (so that edges go through centres), on whole pixels.
        int grain = (n % 3 == 0) ? 1 : (n % 3 == 1) ? 8 : 16;
        int span = 16 * (2 + int(rng() % 40));
        int ox = int(rng() % (16 * 600)), oy = int(rng() % (16 * 440));
        Corner c[3];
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
        Corner c[3];
        int ox = int(rng() % (16 * 500)), oy = int(rng() % (16 * 380));
        for (auto& p : c)
            p = {ox + int(rng() % 1600), oy + int(rng() % 1600), 1 + int(rng() % 65534), int(rng() % 256),
                 (rng() & 1) ? 255 : 0, int(rng() % 256)};
        auto r = setup(c[0], c[1], c[2]);
        if (!r) continue;
        // The plane, in floating point, from the corners as given.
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
                // outside 0 .. 255 is cut to the end.
                const int corner[3][3] = {{c[0].r, c[0].g, c[0].b}, {c[1].r, c[1].g, c[1].b}, {c[2].r, c[2].g, c[2].b}};
                for (int k = 0; k < 3; k++) {
                    double d1 = corner[1][k] - corner[0][k], d2 = corner[2][k] - corner[0][k];
                    double cx = (d1 * (c[2].y - c[0].y) - d2 * (c[1].y - c[0].y)) / area;
                    double cy = (d2 * (c[1].x - c[0].x) - d1 * (c[2].x - c[0].x)) / area;
                    double wantc = corner[0][k] + cx * (16 * x + 8 - c[0].x) + cy * (16 * y + 8 - c[0].y);
                    int gotc = Record::channel(r->g[3 * k] + r->g[3 * k + 1] * uint32_t(x) + r->g[3 * k + 2] * uint32_t(y));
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
        auto pb = find_scene("sheet")->make(seed);
        std::vector<int> times(SCREEN_W * SCREEN_H);
        for (const Record& r : pb)
            for (int y = r.ymin(); y <= r.ymax(); y++)
                for (int x = r.xmin(); x <= r.xmax(); x++) times[y * SCREEN_W + x] += covers(r, x, y);
        for (int i = 0; i < SCREEN_W * SCREEN_H; i++)
            CHECK(times[i] == 1, "sheet %u: pixel %d,%d is in %d triangles", seed, i % SCREEN_W, i / SCREEN_W, times[i]);
    }
    std::printf("sheet: every pixel in exactly one triangle, 5 sheets\n");
}

// A triangle that hangs over the screen is cut to it before it is rounded, so
// the cut edges get new corners on the screen's sides, a 32nd of a pixel off
// at most. What is drawn is then the uncut triangle's pixels but for those
// whose centre is within that 32nd of a cut edge: an edge is at most 800
// pixels long on the screen, so 25 pixels an edge at the very most. Depth is
// cut along with the corners and rounded once more at the new ones: it stays
// within one unit, and a 16th of a pixel's worth of its slope, of the uncut
// triangle's plane.
void test_clip() {
    std::mt19937 rng(13);
    long inside = 0, differ = 0, pieces = 0, depths = 0;
    for (int n = 0; n < 400; n++) {
        Corner c[3];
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
                    int red = Record::channel(r.g[0] + r.g[1] * uint32_t(x) + r.g[2] * uint32_t(y));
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

void test_passes() {
    for (const Scene& scene : scenes()) {
        for (unsigned seed = 1; seed <= 3; seed++) {
            auto pb = scene.make(seed);
            CHECK(!pb.empty() && pb.size() <= size_t(MAX_TRIANGLES), "%s: %zu triangles", scene.name.c_str(), pb.size());
            Stats s;
            Frame a = render(pb, 0x0841, &s), b = immediate(pb, 0x0841);
            long differ = 0;
            for (size_t i = 0; i < a.size(); i++) differ += a[i] != b[i];
            CHECK(differ == 0, "%s seed %u: %ld pixels differ between the passes and the plain way", scene.name.c_str(),
                  seed, differ);
            CHECK(s.hsr.pixels_inside >= uint64_t(SCREEN_W * SCREEN_H) - s.pixels_background, "%s: counters", scene.name.c_str());
        }
    }
    std::printf("passes: %zu scenes, 3 seeds each, the same picture as the plain way\n", scenes().size());
}

}  // namespace

int run_tests() {
    test_coverage();
    test_depth();
    test_sheet();
    test_clip();
    test_passes();
    std::printf(failures ? "%d FAILED\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
