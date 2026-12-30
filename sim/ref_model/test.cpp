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
//  6. The frame of vertices, triangles and lists: test_indexed.
//  7. What was added since: material modes, translucent triangles, textures with alpha, the alpha test.
#include <cmath>
#include <cstdio>
#include <fstream>
#include <random>
#include <set>
#include <sstream>
#include <string>

#include "gpu.hpp"
#include "indexed.hpp"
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
            CHECK((p.u & 0xFFF) == v[3] && (p.v & 0xFFF) == v[4], "%s: %d %d", text, p.u, p.v);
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
            // 128 MIP levels, 512 fog, 1024 trilinear. Without 128 it is level 0, whatever the word says; here the word is
            // the level then.
            Record r{};
            int mode = int(v[0]);
            r.shade[18] = (mode >> 7 & 1 ? uint32_t(v[4]) & 0xFFFF : 0) | uint32_t(mode >> 4 & 1) << 16 | uint32_t(mode >> 5 & 1) << 17 |
                      uint32_t(mode >> 7 & 1) << 18 | uint32_t(mode >> 10 & 1) << 19 | uint32_t(mode >> 9 & 1) << 20 |
                      uint32_t(mode >> 3 & 1) << 21 | uint32_t(v[3]) << 22;
            r.shade[19] = uint32_t(v[17]) | uint32_t(v[1]) << 24 | uint32_t(v[2]) << 28;
            whole.fog = fog_table(int(v[5]));
            whole.fog_colour = uint16_t(v[6]);
            uint32_t value[Record::PLANES] = {uint32_t(v[10]) << 16 | 0x1234, uint32_t(v[11]) << 16 | 0xFEDC, uint32_t(v[12]) << 16,
                                              uint32_t(v[13]), uint32_t(v[14]), uint32_t(v[15]), 0, 0, 255u << 16};
            int w = shade_pixel(r, value, int(v[9]), int(v[7]), int(v[8]), whole);
            CHECK(w == v[16], "%s: %d", text, w);
        } else {
            CHECK(false, "a line of an unknown kind: %s", text);
        }
    }
    CHECK(lines > 10000, "only %ld lines in %s", lines, golden.c_str());
    std::printf("pixel: %ld cases as the Voodoo-class model has them\n", lines);
}

// Two textures, the vertices' colour and the alphas against what the Voodoo-class project's model gives
// (golden/combine_vectors.txt; scripts/combine_vectors.py): its order is ours with the vertex colour last.
void test_combine() {
    std::ifstream in("sim/ref_model/golden/combine_vectors.txt");
    CHECK(in.good(), "cannot read the combine vectors");
    World world;
    world.mem.resize(192);
    char kind;
    int two, mode, first, second, r, g, b, vertex, constant, leave, red, green, blue, alpha;
    long lines = 0, off = 0, same_order = 0;
    while (in >> kind >> two >> mode >> first >> second >> r >> g >> b >> vertex >> constant >> leave >> red >> green >> blue >> alpha) {
        lines++;
        world.mem[64] = uint16_t(first), world.mem[128] = uint16_t(second);      // textures of one texel
        const uint32_t look = 1u << 16 | uint32_t(TEX_4444) << 27;
        Record rec{};
        rec.shade[18] = look, rec.shade[19] = 64;
        rec.shade[20] = uint32_t(BLEND_ALPHA) | uint32_t(leave) << 6 | uint32_t(constant) << 8;
        rec.shade[29] = Record::combine_bits(mode, true);
        if (two >= 0) {
            const int how[6] = {BLEND_MODULATE, BLEND_MODULATE2, BLEND_ADD, BLEND_SIGNED, BLEND_ALPHA, BLEND_ALPHA};
            rec.shade[27] = look, rec.shade[28] = 128;
            rec.shade[29] |= uint32_t(how[two]) | 255u << 3 | 1u << 11 | Record::alpha_bits(two == 2 || two == 4, two == 2 || two == 5) << 16;
        }
        uint32_t value[Record::PLANES] = {uint32_t(r) << 16, uint32_t(g) << 16, uint32_t(b) << 16, 0, 0, 1u << 31, 0, 0, uint32_t(vertex) << 16};
        Rgba c = shade_colour(rec, value, 1000, true, world);
        CHECK(c.r == red && c.g == green && c.b == blue, "two %d, mode %d, %04x %04x: %d %d %d, not %d %d %d", two, mode, first, second, c.r, c.g, c.b, red, green, blue);
        // Three factors in another order: a step at most, and none if one of them is 255.
        const int texel = first >> 12 & 15;
        const bool plain = constant == 255 || vertex == 255 || texel == 15 || leave;
        CHECK(std::abs(c.a - alpha) <= 1, "alpha %d, not %d", c.a, alpha);
        if (texel == 15 || leave & 1) CHECK(c.a == alpha, "alpha %d, not %d: %s", c.a, alpha, plain ? "one factor less" : "");
        off += c.a != alpha;
        // Multiplied both ways the order hardly shows; without a second texture not at all.
        rec.shade[29] &= ~Record::combine_bits(0, true);
        if (two < 0) {
            Rgba d = shade_colour(rec, value, 1000, true, world);
            CHECK(d.r == c.r && d.g == c.g && d.b == c.b && d.a == c.a, "one texture, and the order shows");
            same_order++;
        }
    }
    CHECK(lines == 12000 && same_order > 1000, "only %ld lines", lines);
    std::printf("combine: %ld pixels of two textures, vertex colour and alphas as the Voodoo-class model has them; %ld alphas a step off\n", lines, off);
}

// Vertex colour in perspective: a pixel's channel as the Voodoo-class project's model has it (golden/persp_colour_vectors.txt), and
// what a whole triangle gives against the plain statement: c / w and 1 / w change evenly on the screen, and c is the one divided by the
// other. By both set-ups, the PC's and the board's.
void test_perspective_colour() {
    std::ifstream in("sim/ref_model/golden/persp_colour_vectors.txt");
    CHECK(in.good(), "cannot read the vectors of colour in perspective");
    char kind;
    long long c, q;
    int want;
    long lines = 0, stopped = 0;
    while (in >> kind >> c >> q >> want) {
        int is = perspective_channel(uint32_t(c), uint32_t(q));
        CHECK(is == want, "C %lld, Q %lld: %d, not %d", c, q, is, want);
        lines++, stopped += want == 255 && 255 * q < 256 * c - 2 * q;
    }
    CHECK(lines == 6000 && stopped > 50, "only %ld lines, %ld stopped at 255", lines, stopped);

    std::mt19937 rng(41);
    World world;
    double worst[2] = {}, linear = 0, by_ratio[7] = {};
    long pixels[2] = {}, off[2] = {}, flat = 0;
    for (int n = 0; n < 9000; n++) {
        const double ratio = std::array{1.0, 1.2, 2.0, 4.0, 16.0, 100.0, 1000.0}[size_t(n % 7)];
        const bool one = n % 5 == 0, with_alpha = n % 3 != 0;
        const int spread = n % 4 ? 1600 : 6000;
        const int colour = std::array{0, 255, 1, 254, int(rng() % 256)}[rng() % 5];
        FixedVertex v[3];
        const int ox = int(rng() % (16 * 260)), oy = int(rng() % (16 * 100));
        for (int i = 0; i < 3; i++) {
            auto any = [&] { return one ? colour : rng() % 3 ? int(rng() % 256) : rng() % 2 ? 255 : 0; };
            v[i] = {ox + int(rng() % unsigned(spread)), oy + int(rng() % unsigned(spread)), 1 + int(rng() % 65534), any(), any(), any()};
            v[i].a = with_alpha ? any() : 255;
            v[i].iw = 1 / (i == 0 ? 1.0 : i == 1 ? ratio : 1 + (ratio - 1) * double(rng() % 1000) / 1000);
        }
        std::swap(v[0], v[rng() % 3]);
        const double area = double(v[1].x - v[0].x) * (v[2].y - v[0].y) - double(v[2].x - v[0].x) * (v[1].y - v[0].y);
        if (std::fabs(area) < 256.0 * 200) continue;
        Material look;
        look.persp_color = true, look.alpha = 255, look.blend = BLEND_ALPHA;
        SourceLog log;
        std::vector<Record> pb;
        log_sources(&log);
        Vertex p[3];
        for (int i = 0; i < 3; i++) p[i] = Vertex{v[i].x / 16.0, v[i].y / 16.0, (v[i].z - 1) / 65533.0, double(v[i].r), double(v[i].g), double(v[i].b), 0, 0, 1 / v[i].iw, 0, 0, double(v[i].a)};
        const int made = submit(pb, p[0], p[1], p[2], true, look);
        log_sources(nullptr);
        if (made != 1) continue;                  // (clipped: the vertices are others then)
        const auto board = board_setup(build_indexed(pb, log), 0);
        CHECK(board.has_value(), "a triangle that the board does not set up");
        if (!board) continue;
        const Record* by[2] = {&pb[0], &*board};
        for (const Record* r : by) CHECK(r->persp_color() && r->persp_alpha() == ((v[0].a & v[1].a & v[2].a) != 255), "the bits for colour and alpha in perspective");
        for (int y = by[0]->ymin(); y <= by[0]->ymax(); y += 5)
            for (int x = by[0]->xmin() + y % 5; x <= by[0]->xmax(); x += 5) {
                if (!covers(*by[0], x, y)) continue;
                double e[3], over = 0, exact[4] = {}, even = 0;
                for (int i = 0; i < 3; i++) {
                    const FixedVertex &a = v[(i + 1) % 3], &b = v[(i + 2) % 3];
                    e[i] = ((double(b.x) - a.x) * (16 * y + 8 - a.y) - (double(b.y) - a.y) * (16 * x + 8 - a.x)) / area;
                    over += e[i] * v[i].iw, even += e[i] * v[i].r;
                    const int of[4] = {v[i].r, v[i].g, v[i].b, v[i].a};
                    for (int k = 0; k < 4; k++) exact[k] += e[i] * v[i].iw * of[k];
                }
                for (int which = 0; which < 2; which++) {
                    uint32_t value[Record::PLANES];
                    for (int k = 0; k < Record::PLANES; k++) {
                        const uint32_t* f = &by[which]->shade[size_t(Record::plane_at(k))];
                        value[k] = f[0] + f[1] * uint32_t(x) + f[2] * uint32_t(y);
                    }
                    const Rgba is = shade_colour(*by[which], value, 1000, true, world);
                    const int got[4] = {is.r, is.g, is.b, is.a};
                    for (int k = 0; k < 4; k++) {
                        const double d = std::fabs(got[k] - exact[k] / over);
                        worst[which] = std::max(worst[which], d), pixels[which]++, off[which] += d > 0.5 + 0.1;
                        if (which) by_ratio[n % 7] = std::max(by_ratio[n % 7], d);
                        if (one && (k < 3 || with_alpha)) {
                            CHECK(got[k] == colour, "one colour %d at all three vertices, %d at a pixel, 1 / w to 1 / %g", colour, got[k], ratio);
                            flat++;
                        }
                    }
                }
                if (ratio >= 4) linear = std::max(linear, std::fabs(even - exact[0] / over));
            }
    }
    CHECK(flat > 10000 && pixels[1] > 500000, "only %ld channels", pixels[1]);
    // The nearest whole number is 0.5 off at most. What the board's set-up adds are its steps' last bits, which count where 1 / w is small.
    const double limit[7] = {0.6, 0.6, 0.6, 0.6, 0.6, 1.5, 3.5};
    CHECK(worst[0] < 0.6, "colour in perspective by the PC's set-up: off by %g", worst[0]);
    for (int k = 0; k < 7; k++) CHECK(by_ratio[k] < limit[k], "colour in perspective by the board's set-up: off by %g, ratio %d", by_ratio[k], k);
    CHECK(off[1] * 1000 < pixels[1], "%ld channels off by more than 0.6", off[1]);
    std::printf("colour in perspective: %ld channels as the Voodoo-class model has them; of whole triangles %ld, off by %.2f at most where 1 / w differs 16 times, %.2f at 100, %.2f at 1,000, %.3f%% by more than 0.6; linear up to %.0f\n",
                lines, pixels[1], by_ratio[4], by_ratio[5], by_ratio[6], 100.0 * double(off[1]) / double(pixels[1]), linear);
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
                    int off = got[k] - int(std::floor(want[k]));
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
                        int off = got[k] - int(std::floor(want));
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
    size_t tested = 0;
    for (const Scene& scene : scenes()) {
        if (scene.demo_only) continue;
        tested++;
        for (unsigned seed = 1; seed <= 3; seed++) {
            World world;
            world.background = 0x0841;
            auto pb = scene.make(seed, world);
            CHECK((!pb.empty() || scene.name == "empty") && pb.size() <= size_t(MAX_TRIANGLES), "%s: %zu triangles", scene.name.c_str(), pb.size());
            Stats s;
            Frame a = render(pb, world, &s), b = immediate(pb, world);
            long differ = 0;
            for (size_t i = 0; i < a.size(); i++) differ += a[i] != b[i];
            CHECK(differ == 0, "%s seed %u: %ld pixels differ between the passes and immediate mode", scene.name.c_str(),
                  seed, differ);
            CHECK(s.hsr.pixels_inside >= uint64_t(SCREEN_W * SCREEN_H) - s.pixels_background, "%s: counters", scene.name.c_str());
        }
    }
    std::printf("passes: %zu scenes, 3 seeds each, the same image as immediate mode\n", tested);
}

// The frame of vertices, triangles and lists (indexed.hpp), set up as the board is to.
void test_indexed() {
    // 1. Every scene: the PC's lists by the edge functions leave no pixel out (the same image as with
    //    bounding boxes and as immediate mode from the same set-up), the order of the vertices changes
    //    nothing, the words say all there is, and the planes are near the vertices' values.
    size_t tested = 0;
    long packed = 0, drift_most = 0, drift_more = 0;
    for (const Scene& scene : scenes()) {
        if (scene.demo_only) continue;
        tested++;
        for (unsigned seed = 1; seed <= 2; seed++) {
            World world;
            SourceLog log;
            log_sources(&log);
            auto pb = scene.make(seed, world);
            log_sources(nullptr);
            IndexedFrame frame = build_indexed(pb, log);
            IndexedStats s;
            s.passes.study = true;
            Frame image = render_indexed(frame, world, &s, &pb);
            // The study of a walk by blocks (walk.hpp): no block is left out by depth in which the triangle would
            // have won a pixel, and leaving blocks out never visits more quads.
            // The walk by blocks gives the image of the walk over the whole box, and visits no more quads.
            IndexedStats box;
            box.passes.old_walk = true;
            CHECK(image == render_indexed(frame, world, &box), "%s: the walk by blocks changes the image", scene.name.c_str());
            CHECK(s.passes.hsr.quads <= box.passes.hsr.quads, "%s: the walk by blocks visits more quads", scene.name.c_str());
            for (const WalkCount* c : {&s.passes.walk.given, &s.passes.walk.sorted}) {
                CHECK(c->wrong == 0, "%s: %llu blocks left out by depth that had a pixel to win", scene.name.c_str(), (unsigned long long)c->wrong);
                CHECK(c->box == box.passes.hsr.quads - box.passes.hsr.quads_over && c->rows <= c->edges && c->exact <= c->cheap && c->cheap <= c->edges &&
                      c->edges <= c->box, "%s: the walk study's counts", scene.name.c_str());
            }
            CHECK(s.passes.hsr.quads - s.passes.hsr.quads_over <= s.passes.walk.given.edges,
                  "%s: the walk visits more quads than the study's count for the edges alone", scene.name.c_str());
            const char* name = scene.name.c_str();
            CHECK(image == render_indexed(build_indexed(pb, log, {.exact = false, .by_tile = true}), world),
                  "%s seed %u: lists by the edge functions and by bounding boxes give different images", name, seed);
            CHECK(image == render_indexed(build_indexed(pb, log, {.exact = true, .by_tile = false}), world),
                  "%s seed %u: the vertices' order changes the image", name, seed);
            std::vector<Record> records(pb.size());
            for (size_t n = 0; n < pb.size(); n++) {
                auto r = board_setup(frame, n);
                CHECK(r.has_value(), "%s: triangle %zu, which the PC drew, is not set up", name, n);
                // (Whether it is translucent the board has from the list entry, not in the record.)
                if (r) r->geom[1] |= pb[n].geom[1] & 0x80000000u, records[n] = *r;
                // The edges are whole numbers: the same as the PC's.
                if (r) CHECK(std::equal(r->geom.begin(), r->geom.begin() + 8, pb[n].geom.begin()), "%s: triangle %zu's edges", name, n);
            }
            CHECK(image == immediate(records, world), "%s seed %u: the passes with the PC's lists and immediate mode differ", name, seed);
            // How far the image has moved from the one drawn from the PC's records: allowed, within limits
            // (2026-12-21: Q's scale is the board's, and the per-pixel MIP arithmetic follows it). Measured
            // over six seeds: without textures 168 pixels at most; with, 8.7% and 2.0% by more than a step.
            {
                Frame old = render(pb, world);
                long differ = 0, more = 0;
                for (size_t i = 0; i < image.size(); i++) {
                    if (image[i] == old[i]) continue;
                    differ++;
                    more += std::abs((image[i] >> 11) - (old[i] >> 11)) > 1 || std::abs((image[i] >> 5 & 63) - (old[i] >> 5 & 63)) > 1 ||
                            std::abs((image[i] & 31) - (old[i] & 31)) > 1;
                }
                bool textured = false;
                for (const IndexedMaterial& m : frame.materials) textured |= m.texture;
                double pixels = double(image.size());
                CHECK(differ <= (textured ? 0.12 : 0.002) * pixels && more <= (textured ? 0.03 : 0.0005) * pixels,
                      "%s seed %u: %ld pixels are not the records' image's, %ld by more than a step", name, seed, differ, more);
                drift_most = std::max(drift_most, differ), drift_more = std::max(drift_more, more);
            }
            CHECK(s.depth_error_max < 4, "%s: depth %.2f units off at a vertex", name, s.depth_error_max);
            CHECK(s.texel_error_max < 0.1, "%s: texture coordinates %.3f texels off at a vertex", name, s.texel_error_max);
            CHECK(s.lod_off_max <= 6, "%s: MIP level %d sixteenths from the PC's", name, s.lod_off_max);
            CHECK(frame.words() == 4 + (frame.long_vertices() ? 12 : 9) * frame.vertices.size() + 3 * frame.triangles.size() + 8 * frame.materials.size() + 301 +
                                       frame.entries.size(), "%s: words", name);
            if (frame.fits()) {
                std::vector<uint16_t> words = frame.pack();
                IndexedFrame back = IndexedFrame::unpack(words);
                CHECK(words.size() == frame.words(), "%s: %zu words packed, %zu counted", name, words.size(), frame.words());
                CHECK(back.vertices == frame.vertices && back.materials == frame.materials && back.offset == frame.offset &&
                          back.entries == frame.entries && back.triangles.size() == frame.triangles.size(),
                      "%s: the words do not give the frame back", name);
                for (size_t n = 0; n < back.triangles.size() && n < frame.triangles.size(); n++)
                    CHECK(back.triangles[n].v == frame.triangles[n].v && back.triangles[n].material == frame.triangles[n].material,
                          "%s: triangle %zu from the words", name, n);
                CHECK(image == render_indexed(back, world), "%s: the image from the words", name);
                packed++;
            }
        }
    }
    CHECK(packed >= 6, "only %ld frames within the format's limits", packed);

    // 2. Set-up does not depend on where the origin is: a triangle moved a tile to the right and one down
    //    has the same steps, and its edge functions and planes give at (x + 32, y + 32) what the other's
    //    give at (x, y). That is what lets the board set a triangle up in each tile's own coordinates.
    std::mt19937 rng(7);
    auto any = [&](int most) { return int(rng() % unsigned(most + 1)); };
    long moved = 0;
    for (int round = 0; round < 3000; round++) {
        IndexedFrame f, g;
        IndexedMaterial m;
        m.texture = true, m.tex_nu = m.tex_nv = 6;
        IndexedMaterial two = m;
        two.pair = 1, m.second = 1;
        f.materials = {m, two};
        f.triangles = {IndexedTriangle{{0, 1, 2}, 0}};
        for (int k = 0; k < 3; k++) {
            IndexedVertex v;
            v.x = any(16 * 500), v.y = any(16 * 400), v.z = 1 + any(65533), v.r = any(255), v.g = any(255), v.b = any(255);
            v.e = any(3), v.q = (1u << 23) + uint32_t(any((1 << 23) - 1)), v.s = any(1 << 22) - (1 << 21), v.t = any(1 << 22) - (1 << 21);
            v.s2 = any(1 << 18) - (1 << 17), v.t2 = any(1 << 18) - (1 << 17);
            f.vertices.push_back(v);
        }
        g = f;
        for (IndexedVertex& v : g.vertices) v.x += 16 * TILE, v.y += 16 * TILE;
        auto a = board_setup(f, 0), b = board_setup(g, 0);
        if (!a || !b || a->xmax() + TILE >= SCREEN_W || a->ymax() + TILE >= SCREEN_H) continue;
        moved++;
        bool same = b->xmin() == a->xmin() + TILE && b->ymin() == a->ymin() + TILE;
        for (int i = 0; i < 3; i++)
            same &= a->a(i) == b->a(i) && a->b(i) == b->b(i) &&
                    int64_t(a->e0(i)) == int64_t(b->e0(i)) + int64_t(16 * b->a(i)) * TILE + int64_t(16 * b->b(i)) * TILE;
        auto plane = [&](const uint32_t* p, const uint32_t* q) {
            same &= p[1] == q[1] && p[2] == q[2] && p[0] == q[0] + q[1] * uint32_t(TILE) + q[2] * uint32_t(TILE);
        };
        plane(&a->geom[8], &b->geom[8]);
        for (int i = 0; i < Record::PLANES; i++) plane(&a->shade[size_t(Record::plane_at(i))], &b->shade[size_t(Record::plane_at(i))]);
        same &= a->shade[18] == b->shade[18] && a->shade[27] == b->shade[27];
        CHECK(same, "round %d: a triangle moved by a tile is set up differently", round);
    }
    CHECK(moved > 1000, "only %ld triangles moved", moved);

    // 3. Culling by the area's sign, and an entry that names no triangle.
    {
        IndexedFrame f;
        f.vertices.resize(4);
        f.vertices[0].x = 160, f.vertices[0].y = 160;
        f.vertices[1].x = 1600, f.vertices[1].y = 160;
        f.vertices[2].x = 160, f.vertices[2].y = 1600;
        f.vertices[3].x = 1600, f.vertices[3].y = 1600;
        for (IndexedVertex& v : f.vertices) v.z = 1000;
        f.triangles = {IndexedTriangle{{0, 1, 2}, 0}, IndexedTriangle{{1, 2, 3}, 0}};   // positive, negative
        f.materials.resize(1);
        for (int cull : {CULL_NONE, CULL_NEGATIVE, CULL_POSITIVE}) {
            f.materials[0].cull = cull;
            CHECK(board_setup(f, 0).has_value() == (cull != CULL_POSITIVE), "culling %d, the triangle of positive area", cull);
            CHECK(board_setup(f, 1).has_value() == (cull != CULL_NEGATIVE), "culling %d, the triangle of negative area", cull);
        }
        f.materials[0].cull = CULL_NEGATIVE;
        f.entries = {0, 1, 7, 0x0FFF};
        f.offset.fill(4);
        f.offset[0] = 0;
        World world;
        IndexedStats s;
        Frame image = render_indexed(f, world, &s);
        long drawn = 0;
        for (uint16_t c : image) drawn += c != world.background;
        CHECK(s.entries == 2 && s.entries_culled == 1, "%llu entries, %llu culled", (unsigned long long)s.entries,
              (unsigned long long)s.entries_culled);
        CHECK(drawn > 300 && drawn < TILE * TILE, "%ld pixels drawn of one triangle in the first tile", drawn);
    }
    // 4. Depth at the pixels of triangles of any shape, thin ones too, against the plane through the vertices.
    double worst_depth = 0;
    long depths = 0;
    for (int round = 0; round < 4000; round++) {
        IndexedFrame f;
        f.materials.resize(1);
        f.triangles = {IndexedTriangle{{0, 1, 2}, 0}};
        int size = round % 4 == 0 ? 16 * 600 : round % 4 == 1 ? 16 * 40 : 16 * 6;
        int ox = any(16 * 630 - std::min(size, 16 * 600)), oy = any(16 * 470 - std::min(size, 16 * 460));
        for (int k = 0; k < 3; k++) {
            IndexedVertex v;
            v.x = ox + any(size), v.y = std::min(oy + any(size), 16 * 480), v.z = 1 + any(65533);
            f.vertices.push_back(v);
        }
        auto r = board_setup(f, 0);
        if (!r) continue;
        const IndexedVertex* c = f.vertices.data();
        double area = double(c[1].x - c[0].x) * (c[2].y - c[0].y) - double(c[2].x - c[0].x) * (c[1].y - c[0].y);
        for (int y = r->ymin(); y <= r->ymax(); y++)
            for (int x = r->xmin(); x <= r->xmax(); x++) {
                if (!covers(*r, x, y)) continue;
                double px = 16 * x + 8, py = 16 * y + 8;
                double w1 = ((px - c[0].x) * (c[2].y - c[0].y) - (c[2].x - c[0].x) * (py - c[0].y)) / area;
                double w2 = ((c[1].x - c[0].x) * (py - c[0].y) - (px - c[0].x) * (c[1].y - c[0].y)) / area;
                double want = c[0].z + w1 * (c[1].z - c[0].z) + w2 * (c[2].z - c[0].z);
                double got = double((r->z0() + r->dzdx() * uint32_t(x) + r->dzdy() * uint32_t(y)) >> 16);
                worst_depth = std::max(worst_depth, std::abs(got - want));
                depths++;
            }
    }
    CHECK(depths > 1000000 && worst_depth < 4, "%ld depths looked at, the furthest %.2f from the plane", depths, worst_depth);

    // 5. A texture turned on the screen: the MIP level from the larger part and half the smaller is the
    //    PC's from the true length, nearly. And a translucent triangle is marked in its lists.
    {
        World world;
        Material look;
        look.texture = true;
        look.tex = add_texture(world, 7, 7, true, [](int u, int v) { return uint16_t(u * 371 + v * 5); });
        SourceLog log;
        log_sources(&log);
        std::vector<Record> pb;
        for (int turn = 0; turn < 24; turn++) {
            double angle = turn * 3.14159265 / 12, cs = std::cos(angle), sn = std::sin(angle), x = 40 + 100 * (turn % 6), y = 40 + 110 * (turn / 6);
            auto at = [&](double dx, double dy, double w) {
                return Vertex{x + dx, y + dy, 0.5, 255, 255, 255, 3 * (cs * dx - sn * dy), 3 * (sn * dx + cs * dy), w};
            };
            submit(pb, at(0, 0, 1), at(80, 0, 1.5), at(0, 80, 2.5), false, look);
        }
        size_t opaque = pb.size();
        submit(pb, {300, 300, 0.2}, {340, 300, 0.2}, {300, 340, 0.2}, true, Material{});
        log_sources(nullptr);
        IndexedFrame frame = build_indexed(pb, log);
        IndexedStats st;
        Frame image = render_indexed(frame, world, &st, &pb);
        CHECK(st.lods == opaque && st.lod_off_max <= 3, "turned textures: %llu triangles, MIP level %d sixteenths from the PC's",
              (unsigned long long)st.lods, st.lod_off_max);
        long marked = 0;
        for (uint16_t e : frame.entries) marked += (e & ENTRY_TRANSLUCENT) != 0 && (e & 0xFFF) == opaque;
        CHECK(marked >= 1 && image[size_t(310 * SCREEN_W + 310)] == 0xFFFF, "the translucent triangle: %ld entries marked, or it is not drawn", marked);
    }

    std::printf("indexed frames: %zu scenes, 2 seeds each, lists by the edge functions leave nothing out; %ld frames to words and back; "
                "%ld triangles set up the same a tile away; %ld depths, furthest %.2f from the plane; culling; "
                "against the records' images at most %ld pixels differ, %ld by more than a step\n",
                tested, packed, moved, depths, worst_depth, drift_most, drift_more);
}

// What a material's words 4 and 5 and the depth functions do, against plain statements of it. (The scenes
// "decals" and "wraps" go through test_passes() and test_indexed() as all do: the walk by blocks there gives the
// image of the walk without them.)
void test_modes() {
    // 1. A texture beyond its sides, filtered, at every sixteenth of a texel from three widths before it to
    //    three behind. By OpenGL's definitions, exact in sixteenths: mirrored, the coordinate is folded at the
    //    sides; and then, as for the edge going on, it is kept half a texel inside, where a texture that
    //    repeats has no texel from the other side in it.
    long looked = 0;
    auto read = [](uint32_t a) { return uint16_t((a * 0x9E37 + 0x1234) ^ (a >> 5)); };
    for (int k : {0, 1, 2, 5, 8}) {
        for (int level : {0, 1, 3}) {
            if (level > k) continue;
            int size = 16 << k, side = 16 << (k - level);   // sixteenths
            for (int u = -3 * size; u < 3 * size; u++) {
                for (int wrap : {WRAP_CLAMP, WRAP_MIRROR}) {
                    int at = u >> level;
                    if (wrap == WRAP_MIRROR) {
                        at = ((at % (2 * side)) + 2 * side) % (2 * side);
                        if (at >= side) at = 2 * side - at;
                    }
                    int kept = std::clamp(at, 8, side - 8), texel_at = std::clamp((wrap == WRAP_MIRROR ? u >> level : at), -3 * side, 3 * side);
                    for (bool down : {false, true}) {
                        Texture tex{64, down ? 3 : k, down ? k : 3, true}, plain = tex;
                        (down ? tex.wrap_v : tex.wrap_u) = wrap;
                        int other = 77;
                        Rgb a = texel(tex, true, down ? other : u, down ? u : other, level, read);
                        Rgb b = texel(plain, true, down ? other : kept << level, down ? kept << level : other, level, read);
                        CHECK(a.r == b.r && a.g == b.g && a.b == b.b, "wrap %d, 2^%d texels, level %d, at %d sixteenths: %d %d %d, plainly %d %d %d",
                              wrap, k, level, u, a.r, a.g, a.b, b.r, b.g, b.b);
                        // The nearest texel: for the mirror, texel n and texel -1 - n are the same.
                        int n = texel_at >> 4, count = side >> 4;
                        if (wrap == WRAP_MIRROR) {
                            while (n < 0 || n >= count) n = n < 0 ? -1 - n : 2 * count - 1 - n;
                        } else {
                            n = std::clamp(n, 0, count - 1);
                        }
                        a = texel(tex, false, down ? other : u, down ? u : other, level, read);
                        b = texel(plain, false, down ? other : (n * 16) << level, down ? (n * 16) << level : other, level, read);
                        CHECK(a.r == b.r && a.g == b.g && a.b == b.b, "wrap %d, 2^%d texels, level %d, nearest at %d", wrap, k, level, u);
                        looked++;
                    }
                }
            }
        }
    }

    // 2. The bias: a triangle with one is the triangle whose vertices were moved, and kept within 1 .. 65534.
    std::mt19937 rng(21);
    auto any = [&](int most) { return int(rng() % unsigned(most + 1)); };
    int stopped = 0;
    for (int round = 0; round < 3000; round++) {
        IndexedFrame f, g;
        f.materials.resize(1);
        f.triangles = {IndexedTriangle{{0, 1, 2}, 0}};
        for (int i = 0; i < 3; i++) {
            IndexedVertex v;
            v.x = any(16 * 639), v.y = any(16 * 479), v.z = 1 + any(65533);
            f.vertices.push_back(v);
        }
        g = f;
        int bias = f.materials[0].depth_bias = any(65535) - 32768;
        for (IndexedVertex& v : g.vertices) {
            int z = v.z + bias;
            v.z = z < 1 ? 1 : z > 65534 ? 65534 : z;
            stopped += v.z != z;
        }
        auto a = board_setup(f, 0), b = board_setup(g, 0);
        CHECK(a.has_value() == b.has_value() && (!a || a->geom == b->geom), "a bias of %d", bias);
    }
    CHECK(stopped > 500, "only %d depths stopped at an end", stopped);
    for (int wrap = -1; wrap <= 4; wrap++)
        for (bool down : {false, true}) {
            IndexedFrame f;
            f.materials.resize(1);
            (down ? f.materials[0].wrap_v : f.materials[0].wrap_u) = wrap;
            CHECK(f.fits() == (wrap >= WRAP_REPEAT && wrap <= WRAP_MIRROR), "wrap mode %d %s", wrap, down ? "down" : "across");
        }

    // 3. What has to be seen in "decals": each panel green all over, each poster's middle in its colour or not.
    //    And every one of the modes is needed for its scene's image: without it, another image.
    auto frame_of = [](const char* name, World& world) {
        SourceLog log;
        log_sources(&log);
        auto pb = find_scene(name)->make(1, world);
        log_sources(nullptr);
        return build_indexed(pb, log);
    };
    World world, textures;
    IndexedFrame decals = frame_of("decals", world), wraps = frame_of("wraps", textures);
    Frame image = render_indexed(decals, world);
    for (int n = 0; n < 6; n++) {
        long green = 0;
        for (int y = 0; y < 96; y++)
            for (int x = 0; x < 96; x++) {
                uint16_t c = image[size_t((8 + 100 * (n / 3) + y) * SCREEN_W + 330 + 100 * (n % 3) + x)];
                green += (c >> 5 & 63) > 45 && c >> 11 < 3 && (c & 31) < 3;
            }
        CHECK(green == 96 * 96, "panel %d: %ld of %d pixels as they should be", n, green, 96 * 96);
    }
    auto wall_colour = [](uint16_t c) { return std::abs(int(c >> 11) - 15) <= 1 && std::abs(int(c & 31) - 16) <= 1; };
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) {
            long of_wall = 0;
            for (int y = 30 + 88 * j; y < 80 + 88 * j; y++)
                for (int x = 30 + 90 * i; x < 80 + 90 * i; x++) of_wall += wall_colour(image[size_t(y * SCREEN_W + x)]);
            CHECK(of_wall == (i == 1 && j == 2 ? 2500 : 0), "poster %d,%d: the wall is seen in %ld of 2500 pixels", i, j, of_wall);
        }
    auto without = [](IndexedFrame f, const World& w, auto&& change) {
        for (IndexedMaterial& m : f.materials) change(m);
        return render_indexed(f, w);
    };
    CHECK(image != without(decals, world, [](IndexedMaterial& m) { m.depth_bias = 0; }), "the bias changes nothing");
    CHECK(image != without(decals, world, [](IndexedMaterial& m) { if (m.depth_func == DEPTH_LEQUAL) m.depth_func = DEPTH_LESS; }), "LEQUAL is LESS");
    CHECK(image != without(decals, world, [](IndexedMaterial& m) { if (m.depth_func == DEPTH_EQUAL) m.depth_func = DEPTH_LEQUAL; }), "EQUAL is LEQUAL");
    Frame wrapped = render_indexed(wraps, textures);
    for (int from : {WRAP_CLAMP, WRAP_MIRROR})
        for (bool down : {false, true})
            CHECK(wrapped != without(wraps, textures, [&](IndexedMaterial& m) { int& w = down ? m.wrap_v : m.wrap_u; if (w == from) w = WRAP_REPEAT; }),
                  "wrap %d %s changes nothing", from, down ? "down" : "across");
    std::printf("modes: %ld places beyond a texture's sides by OpenGL's definitions, 3000 biased triangles, the panels and posters\n", looked);
}

// Two textures at once are the second as a pass of its own over the first: a frame with every triangle of two textures made into
// two of one, the second translucent, white, where the depth is equal, gives the same image to the last bit. Where two surfaces are at the same
// depth both second passes show, and not so in one; and fog comes in between. So: scenes without the one, and without the other but in few places.
IndexedFrame second_as_a_pass(const IndexedFrame& f) {
    IndexedFrame g = f;
    std::vector<int> pass_of(f.triangles.size(), -1);
    for (size_t n = 0; n < f.triangles.size(); n++) {
        const IndexedMaterial& m = f.materials[f.triangles[n].material];
        if (!m.second) continue;
        IndexedMaterial two = f.materials[size_t(m.second)];
        IndexedTriangle t = f.triangles[n];
        for (uint16_t& at : t.v) {
            IndexedVertex v = f.vertices[at];
            int by = 1 << two.scale;
            v.s = two.pair ? v.s2 * 16 * by : v.s * by, v.t = two.pair ? v.t2 * 16 * by : v.t * by;
            v.r = v.g = v.b = 255;
            at = uint16_t(g.vertices.size());
            g.vertices.push_back(v);
        }
        two.depth_func = DEPTH_EQUAL, two.no_write = true, two.dither = m.dither, two.depth_bias = m.depth_bias, two.cull = m.cull;
        two.pair = two.scale = 0;
        t.material = uint8_t(g.materials.size());
        auto same = std::find(g.materials.begin() + long(f.materials.size()), g.materials.end(), two);
        if (same != g.materials.end()) t.material = uint8_t(same - g.materials.begin());
        else g.materials.push_back(two);
        pass_of[n] = int(g.triangles.size());
        g.triangles.push_back(t);
    }
    for (IndexedMaterial& m : g.materials) m.second = 0;
    for (IndexedVertex& v : g.vertices) v.s2 = v.t2 = 0;
    g.entries.clear();
    for (size_t tile = 0; tile < size_t(TILES); tile++) {
        uint32_t from = f.offset[tile], to = f.offset[tile + 1];
        g.offset[tile] = uint32_t(g.entries.size());
        for (bool pass : {false, true})
            for (uint32_t i = from; i < to; i++) {
                int n = pass_of[f.entries[i] & 0xFFF];
                if (!pass) g.entries.push_back(f.entries[i]);
                else if (n >= 0) g.entries.push_back(uint16_t(n) | ENTRY_TRANSLUCENT);
            }
    }
    g.offset[TILES] = uint32_t(g.entries.size());
    return g;
}

void test_two_textures() {
    long triangles = 0, most = 0;
    struct Case {
        const char* name;
        unsigned seed;
        long allowed;
    };
    for (auto [name, seed, allowed] : {Case{"pairs", 1, 0}, Case{"pairs", 2, 0}, Case{"pairs", 3, 0}, Case{"pairs", 4, 0}, Case{"combines", 2, 0}, Case{"combines", 4, 0}, Case{"halls", 41, 200}, Case{"halls", 44, 200},
                                       Case{"halls", 63, 200}}) {
        World world;
        SourceLog log;
        log_sources(&log);
        auto pb = find_scene(name)->make(seed, world);
        log_sources(nullptr);
        IndexedFrame once = build_indexed(pb, log), twice = second_as_a_pass(once);
        CHECK(once.fits() && once.long_vertices() && (std::string(name) == "combines" || !twice.long_vertices()), "%s %u: the frame", name, seed);
        IndexedStats a, b;
        Frame one = render_indexed(once, world, &a), two = render_indexed(twice, world, &b);
        long differ = 0;
        for (size_t i = 0; i < one.size(); i++) differ += one[i] != two[i];
        CHECK(differ <= allowed, "%s %u: %ld pixels are not as with a second pass", name, seed, differ);
        triangles += long(twice.triangles.size() - once.triangles.size()), most = std::max(most, differ);
        CHECK(twice.triangles.size() > once.triangles.size() + 50, "%s %u: only %zu triangles of two textures", name, seed, twice.triangles.size() - once.triangles.size());
        // One lookup a pixel, unless one of the textures is of two levels there.
        const TexCache &c = a.passes.shade.caches[0], &d = b.passes.shade.caches[0];
        CHECK(c.lookups <= d.lookups && (allowed ? c.looked <= d.looked : c.looked == d.looked), "%s %u: %llu lookups of %llu texels in one pass, %llu of %llu in two", name, seed,
              (unsigned long long)c.lookups, (unsigned long long)c.looked, (unsigned long long)d.lookups, (unsigned long long)d.looked);
    }
    std::printf("two textures: %ld triangles as with a second pass, at most %ld pixels not (surfaces at equal depth)\n", triangles, most);
}

// A material with a fixed MIP level is sampled from that level, with perspective and without, bilinear and trilinear.
void test_fixed_level() {
    World world;
    Texture tex = add_texture(world, 6, 6, true, [](int, int) { return uint16_t(0); });
    for (int level = 0; level <= 6; level++)       // each level one colour of its own
        for (int v = 0; v < 64; v++)
            for (int u = 0; u < 64; u++) world.mem[texels_around(tex, false, u << 4, v << 4, level).addr[0]] = uint16_t(level << 11);
    int looked = 0;
    for (double away : {1.0, 1.5, 4.0, 30.0}) {
        for (int level = 0; level <= 6; level++) {
            for (bool trilinear : {false, true}) {
                Material m;
                m.texture = true, m.tex = tex, m.mip = false, m.level = level, m.trilinear = trilinear, m.dither = false;
                std::vector<Record> pb;
                submit(pb, Vertex{0, 0, 0.5, 255, 255, 255, 0, 0, 1}, Vertex{200, 0, 0.5, 255, 255, 255, 40, 0, 1},
                       Vertex{0, 200, 0.5, 255, 255, 255, 0, 900, away}, false, m);
                const Record& r = pb.at(0);
                for (int y = 2; y < 190; y += 17) {
                    uint32_t value[Record::PLANES];
                    for (int i = 0; i < 6; i++) value[i] = r.shade[size_t(3 * i)] + r.shade[size_t(3 * i + 1)] * 4 + r.shade[size_t(3 * i + 2)] * uint32_t(y);
                    int got = to565(shade_colour(r, value, 0, false, world), 0, 0, false) >> 11;
                    CHECK(got == level, "fixed level %d, w %g at the far vertex, line %d: sampled from level %d", level, away, y, got);
                    looked++;
                }
            }
        }
    }
    std::printf("fixed level: %d pixels, each sampled from its material's level\n", looked);
}

// Translucent triangles: the blender against its formulas in floating point, the order things are drawn in, and that
// each part of a material's word 6 is needed for the image of "glass".
void test_glass() {
    // 1. Within a step of the exact value, never beyond 0 .. 255, and exact at both ends of the alpha.
    double worst = 0;
    for (int blend = 0; blend < 6; blend++)
        for (int alpha : {0, 1, 63, 127, 128, 200, 254, 255})
            for (int s = 0; s < 256; s++)
                for (int d = 0; d < 256; d++) {
                    double a = alpha / 255.0, want = blend == BLEND_ADD ? std::min(d + s * a, 255.0) : blend == BLEND_ALPHA ? d + (s - d) * a
                                                    : blend == BLEND_MODULATE ? d * s / 255.0 : blend == BLEND_MODULATE2 ? std::min(2 * d * s / 255.0, 255.0)
                                                    : blend == BLEND_SIGNED ? std::clamp(d + s - 127.5, 0.0, 255.0) : s;
                    Rgb c = over(blend, alpha, {s, d, s}, {d, s, d});
                    CHECK(c.r == c.b && c.r >= 0 && c.r <= 255 && std::abs(c.r - want) < 2, "blend %d, alpha %d, %d over %d: %d, exactly %.2f", blend, alpha, s, d, c.r, want);
                    worst = std::max(worst, std::abs(c.r - want));
                    // And to the bit: the specification's words (docs/gpu-spec.md, OUT-5), in whole and rounded down.
                    double w = (alpha + (alpha >= 128)) / 256.0;
                    int exact = blend == BLEND_ADD ? int(std::min(d + std::floor(s * w), 255.0)) : blend == BLEND_ALPHA ? int(std::floor(d + (s - d) * w))
                                : blend == BLEND_MODULATE ? int(std::floor(d * (s + 1) / 256.0)) : blend == BLEND_MODULATE2 ? int(std::min(std::floor(d * (s + 1) / 128.0), 255.0))
                                : blend == BLEND_SIGNED ? std::max(0, std::min(255, d + s - 128)) : s;
                    CHECK(c.r == exact, "blend %d, alpha %d, %d over %d: %d, by the specification %d", blend, alpha, s, d, c.r, exact);
                    if (blend == BLEND_ALPHA && (alpha == 0 || alpha == 255)) CHECK(c.r == (alpha ? s : d), "alpha %d, %d over %d: %d", alpha, s, d, c.r);
                    if (blend == BLEND_ADD && alpha == 0) CHECK(c.r == d, "nothing of %d added to %d: %d", s, d, c.r);
                    if (blend == BLEND_MODULATE && s == 255) CHECK(c.r == d, "%d times white: %d", d, c.r);
                    if ((blend == BLEND_MODULATE2 && s == 127) || (blend == BLEND_SIGNED && s == 128)) CHECK(c.r == d, "blend %d, what changes nothing over %d: %d", blend, d, c.r);
                    if (blend >= BLEND_MODULATE2 && s == 128) CHECK(c.r - d <= 1 && c.r >= d, "blend %d, the fog's grey over %d: %d", blend, d, c.r);
                }

    // 2. The order. Red and then blue at half over black is not blue and then red; what is opaque and farther, given
    //    last, lies under both; what is opaque and nearer hides them.
    auto drawn = [](const std::vector<int>& order) {
        World world;
        world.background = 0;
        SourceLog log;
        log_sources(&log);
        std::vector<Record> pb;
        for (int k : order) {
            Material m;
            m.dither = false, m.depth_write = k >= 2, m.blend = BLEND_ALPHA, m.alpha = 128;
            double z = k == 2 ? 0.8 : k == 3 ? 0.1 : 0.5, r = k == 0 ? 255 : 0, g = k == 2 ? 255 : 0, b = k == 1 || k == 3 ? 255 : 0;
            submit(pb, {10, 10, z, r, g, b}, {90, 10, z, r, g, b}, {10, 90, z, r, g, b}, k < 2, m);
        }
        log_sources(nullptr);
        IndexedFrame f = build_indexed(pb, log);
        Frame image = render_indexed(f, world);
        CHECK(image == immediate(pb, world), "the order: passes and immediate mode differ");
        Rgb c = expand565(image[size_t(20 * SCREEN_W + 20)]);
        return std::array<int, 3>{c.r, c.g, c.b};
    };
    auto near = [](std::array<int, 3> c, int r, int g, int b) { return std::abs(c[0] - r) < 10 && std::abs(c[1] - g) < 10 && std::abs(c[2] - b) < 10; };
    CHECK(near(drawn({0, 1}), 64, 0, 128), "red, then blue over it");
    CHECK(near(drawn({1, 0}), 128, 0, 64), "blue, then red over it");
    CHECK(near(drawn({0, 1, 2}), 64, 64, 128), "green under both, though given last");
    CHECK(near(drawn({3, 0, 1}), 0, 0, 255) && near(drawn({0, 1, 3}), 0, 0, 255), "blue in front of both");

    // 3. "glass", with something left out.
    World world;
    SourceLog log;
    log_sources(&log);
    auto pb = find_scene("glass")->make(1, world);
    log_sources(nullptr);
    IndexedFrame glass = build_indexed(pb, log);
    CHECK(glass.fits(), "glass does not fit a frame: %zu vertices, %zu materials", glass.vertices.size(), glass.materials.size());
    IndexedStats st;
    Frame image = render_indexed(glass, world, &st);
    for (int tile = 0; tile < TILES; tile++) {
        bool behind = false;
        for (uint32_t i = glass.offset[size_t(tile)]; i < glass.offset[size_t(tile) + 1]; i++) {
            bool over_it = glass.entries[i] & ENTRY_TRANSLUCENT;
            CHECK(over_it || !behind, "tile %d: an opaque entry behind a translucent one", tile);
            behind = over_it;
        }
    }
    auto without = [&](auto&& change) {
        IndexedFrame f = glass;
        for (IndexedMaterial& m : f.materials) change(m);
        return render_indexed(f, world);
    };
    for (int blend = 0; blend < 4; blend++)
        CHECK(image != without([&](IndexedMaterial& m) { if (m.blend == blend) m.blend = blend ^ 1; }), "blend %d changes nothing", blend);
    CHECK(image != without([](IndexedMaterial& m) { m.alpha = 255; }), "the alpha changes nothing");
    CHECK(image != without([](IndexedMaterial& m) { m.no_write = true; }), "depth write changes nothing");
    IndexedFrame bad = glass;
    // An opaque entry behind a translucent one is passed over: the image without it.
    bad.entries.push_back(0), bad.offset[TILES]++;
    CHECK((glass.entries.back() & ENTRY_TRANSLUCENT) && image == render_indexed(bad, world), "an opaque entry behind a translucent one");
    for (int blend : {-1, 6, 7}) {
        bad = glass, bad.materials[0].blend = blend;
        CHECK(!bad.fits(), "blend %d fits", blend);
    }
    for (int alpha : {-1, 256}) {
        bad = glass, bad.materials[0].alpha = alpha;
        CHECK(!bad.fits(), "alpha %d fits", alpha);
    }

    // 4. "overlays": each of the two functions is needed, and is not another one; the fog on them too.
    World w2;
    SourceLog log2;
    log_sources(&log2);
    auto pb2 = find_scene("overlays")->make(1, w2);
    log_sources(nullptr);
    IndexedFrame overlays = build_indexed(pb2, log2);
    CHECK(overlays.fits(), "overlays does not fit a frame");
    Frame with = render_indexed(IndexedFrame::unpack(overlays.pack()), w2);
    CHECK(with == render_indexed(overlays, w2), "overlays, packed and unpacked");
    auto changed = [&](auto&& change) {
        IndexedFrame f = overlays;
        for (IndexedMaterial& m : f.materials) change(m);
        return render_indexed(f, w2);
    };
    for (int blend : {BLEND_MODULATE2, BLEND_SIGNED}) {
        for (int other = 0; other < 6; other++)
            if (other != blend) CHECK(with != changed([&](IndexedMaterial& m) { if (m.blend == blend) m.blend = other; }), "blend %d for %d changes nothing", other, blend);
        CHECK(with != changed([&](IndexedMaterial& m) { if (m.blend == blend) m.fog = false; }), "fog with blend %d changes nothing", blend);
        CHECK(with == changed([&](IndexedMaterial& m) { if (m.blend == blend && !m.alpha_ref) m.alpha = 77; }), "the alpha changes something with blend %d", blend);
    }
    std::printf("translucent: the blender within %.2f of exact; the order; glass: %llu fragments, %llu quads, %.1f of 1024 pixels a tile\n", worst,
                (unsigned long long)st.passes.shade.fragments, (unsigned long long)st.passes.hsr.quads_over, st.passes.shade.fragments / 300.0);
}

// Texels with alpha (docs/gpu-spec.md, TEX-2 and OUT-16).
// A frame cut into batches of tiles is the picture of the whole.
void test_batches() {
    for (bool columns : {false, true})
        for (int tile = 0; tile < TILES; tile++) CHECK(TileRun::tile_at(TileRun::place_of(tile, columns), columns) == tile, "tile %d has another place", tile);
    CHECK((TileRun{20, 1, true}.has(280) && !TileRun{20, 1, true}.has(0) && !TileRun{20, 1, true}.has(21)), "from the second tile of a column to the first of the next");

    struct Case { const char* scene; unsigned seed; CutLimits limits; size_t at_least; };
    CutLimits few_vertices, few_triangles, few_materials, few_entries;
    few_vertices.vertices = 420, few_triangles.triangles = 150, few_materials.materials = 40, few_entries.entries = 300;
    for (const Case& c : {Case{"town", 1, few_vertices, 5}, Case{"glass", 1, few_triangles, 2}, Case{"sprites", 1, few_vertices, 3}, Case{"overlays", 1, few_entries, 3},
                          Case{"pairs", 1, few_materials, 3}, Case{"mesh", 1, few_entries, 10}, Case{"plain", 1, {}, 1}}) {
        World world;
        SourceLog log;
        log_sources(&log);
        auto pb = find_scene(c.scene)->make(c.seed, world);
        log_sources(nullptr);
        IndexedScene scene = build_indexed_scene(pb, world, log);
        const IndexedFrame& f = scene.frame;
        const Frame whole = render_indexed(f, world);
        for (bool columns : {false, true}) {
            const std::vector<Batch> batches = cut(f, columns, c.limits);
            CHECK(batches.size() >= c.at_least, "%s: %zu batches", c.scene, batches.size());
            Frame joined(whole.size());
            int at = 0;
            for (const Batch& b : batches) {
                CHECK(b.run.columns == columns && b.run.begin() == at && b.run.end() > at, "%s: a batch begins at %d, not %d", c.scene, b.run.begin(), at);
                at = b.run.end();
                CHECK(b.frame.fits() && int(b.frame.vertices.size()) <= c.limits.vertices && int(b.frame.triangles.size()) <= c.limits.triangles &&
                      int(b.frame.materials.size()) <= c.limits.materials && int(b.frame.entries.size()) <= c.limits.entries, "%s: a batch is too much", c.scene);
                const IndexedFrame sent = IndexedFrame::unpack(b.frame.pack());
                std::vector<bool> used(sent.vertices.size());
                for (const IndexedTriangle& t : sent.triangles) for (uint16_t v : t.v) used.at(v) = true;
                CHECK(std::find(used.begin(), used.end(), false) == used.end(), "%s: a vertex that no triangle has", c.scene);
                Lists lists;
                const std::vector<Record> records = board_records(sent, &lists);
                render_run(records, world, b.run, joined, nullptr, lists);
            }
            CHECK(at == TILES, "%s: the batches end at tile %d", c.scene, at);
            CHECK(joined == whole, "%s in %zu batches %s is another picture", c.scene, batches.size(), columns ? "by columns" : "by rows");
        }
        bool threw = false;
        CutLimits none;
        none.triangles = 0;
        try { cut(f, false, none); } catch (const std::invalid_argument&) { threw = true; }
        CHECK(threw, "%s: a tile that is too much by itself was cut", c.scene);
    }
    std::printf("batches: 7 scenes cut by each of the limits, by rows and by columns, the picture of the whole\n");
}

void test_texture_alpha() {
    // 1. Every word, read as each format, by the specification: which bits, and widened by repeating the upper ones.
    auto widen = [](int value, int bits) {
        int out = 0;
        for (int at = 7; at >= 0; at--) out |= (value >> (bits - 1 - (7 - at) % bits) & 1) << at;
        return out;
    };
    for (int word = 0; word < 65536; word++) {
        const int red[3] = {word / 2048, word / 1024 % 32, word / 256 % 16}, green[3] = {word / 32 % 64, word / 32 % 32, word / 16 % 16};
        const int blue[3] = {word % 32, word % 32, word % 16}, bits[3] = {5, 5, 4};
        const int want_a[3] = {255, word >= 32768 ? 255 : 0, widen(word / 4096, 4)};
        for (int f = 0; f < 3; f++) {
            Rgba c = expand(f, uint16_t(word));
            CHECK(c.r == widen(red[f], bits[f]) && c.g == widen(green[f], f ? bits[f] : 6) && c.b == widen(blue[f], bits[f]) && c.a == want_a[f],
                  "word %04x, format %d: %d %d %d, alpha %d", word, f, c.r, c.g, c.b, c.a);
        }
    }

    // 2. The alpha goes the way the colours go: where every texel's alpha is its red, so is what comes out, filtered,
    //    between two levels, with the material's alpha beside a red of the same at the vertices.
    World world;
    std::mt19937 rng(5);
    world.mem.resize(64 + texture_words(5, 5, true));
    for (uint16_t& w : world.mem) {
        w = uint16_t(rng());
        w = uint16_t((w & 0x0FFF) | (w & 0x0F00) << 4);
    }
    long cases = 0;
    std::set<int> seen;
    for (int n = 0; n < 60000; n++) {
        int own = n % 3 ? int(rng() % 256) : 255;
        Record r{};
        r.shade[18] = uint32_t(rng() % 90) | 1u << 16 | uint32_t(rng() % 4 != 0) << 17 | uint32_t(rng() % 4 != 0) << 18 | uint32_t(rng() % 2) << 19 | 1u << 22 | uint32_t(TEX_4444) << 27;
        r.shade[19] = 64 | 5u << 24 | 5u << 28;
        r.shade[20] = uint32_t(BLEND_ALPHA) | uint32_t(own) << 8;
        uint32_t value[Record::PLANES] = {uint32_t(own) << 16, uint32_t(rng() % 256) << 16, uint32_t(rng() % 256) << 16, uint32_t(rng()) >> 5, uint32_t(rng()) >> 5, 1u << 31, 0, 0, 255u << 16};
        Rgba c = shade_colour(r, value, 1000, true, world);
        CHECK(c.a == c.r && c.a >= 0 && c.a <= 255, "alpha %d, red %d, material %08x, own %d", c.a, c.r, r.shade[18], own);
        seen.insert(c.a);
        // Read as 565 there is no alpha: the material's own. Without a texture too.
        r.shade[18] &= ~(3u << 27);
        CHECK(shade_colour(r, value, 1000, true, world).a == own, "565: the material's alpha %d", own);
        r.shade[18] &= ~(1u << 16);
        CHECK(shade_colour(r, value, 1000, true, world).a == own, "no texture: the material's alpha %d", own);
        cases++;
    }
    CHECK(seen.size() > 200, "only %zu different alphas", seen.size());

    // 3. MIP levels: a colour weighs as much as its texel is there. Three transparent green texels and a red one make red
    //    of a quarter (4444), or nothing (1555), whose colour is still the red one's.
    for (int format : {TEX_1555, TEX_4444}) {
        World w;
        Texture t = add_texture(w, 1, 1, true, format == TEX_1555 ? +[](int u, int v) { return uint16_t(u + v ? 0x03E0 : 0xFC00); }
                                                                  : +[](int u, int v) { return uint16_t(u + v ? 0x00F0 : 0xFF00); }, format);
        CHECK(t.format == format && w.mem[t.base + 4] == (format == TEX_1555 ? 0x7C00 : 0x4F00), "format %d: the smaller level is %04x", format, w.mem[t.base + 4]);
    }

    // 4. "sprites", with something left out.
    World scene;
    SourceLog log;
    log_sources(&log);
    auto pb = find_scene("sprites")->make(1, scene);
    log_sources(nullptr);
    IndexedFrame f = build_indexed(pb, log);
    CHECK(f.fits(), "sprites does not fit a frame: %zu materials", f.materials.size());
    Frame image = render_indexed(f, scene);
    CHECK(image == render_indexed(IndexedFrame::unpack(f.pack()), scene), "sprites, packed and unpacked");
    auto differ = [&](auto&& change) {
        IndexedFrame g = f;
        for (IndexedMaterial& m : g.materials) change(m);
        Frame other = render_indexed(g, scene);
        long n = 0;
        for (size_t i = 0; i < image.size(); i++) n += image[i] != other[i];
        return n;
    };
    for (int format = 0; format < 3; format++)
        CHECK(differ([&](IndexedMaterial& m) { if (m.texture && m.tex_format == format) m.tex_format = (format + 1) % 3; }) > 5000, "format %d changes little", format);
    CHECK(differ([](IndexedMaterial& m) { if (m.texture && m.alpha) m.alpha = 255; }) > 5000, "the material's alpha beside the texel's changes little");
    IndexedFrame bad = f;
    bad.materials[0].tex_format = 3;
    CHECK(!bad.fits(), "format 3 fits");
    std::printf("texture alpha: 3 x 65536 words, %ld pixels of which the alpha is the red; sprites: %zu materials\n", cases, f.materials.size());
}

// The alpha test (docs/alpha-test.md, docs/gpu-spec.md DEP-10). Pass 2A lets through what may be seen, the end settles
// it; immediate mode takes each triangle in turn. They have to agree on every pixel.
void test_alpha_test() {
    // 1. Tiles full of triangles at few places and few depths, so that equal ones meet; every depth function, with and
    //    without depth write, whole tiles covered (whose blocks have a farthest depth) and small ones.
    World world;
    world.background = 0x0841;
    const Texture holes = add_texture(world, 3, 3, false, [](int u, int v) { return uint16_t((u * 5 + v * 3) % 7 * 2 << 12 | 0xFFF); }, TEX_4444);
    std::mt19937 rng(11);
    uint64_t shaded = 0, clear = 0, hidden = 0, blocks_hidden = 0, behind = 0, skipped[4] = {};
    long plain_hidden = 0, tiles = 0;
    for (int round = 0; round < 40; round++) {
        std::vector<Record> pb;
        bool any_cut_out = round % 8 != 0;
        for (int tile = 0; tile < TILES; tile++) {
            struct Place { double x, y, w, h, z, slope; } places[3];
            for (Place& p : places) {
                bool whole = rng() % 2;
                p = {whole ? 0.0 : double(rng() % 20), whole ? 0.0 : double(rng() % 20), whole ? 63.0 : 4 + rng() % 30, whole ? 63.0 : 4 + rng() % 30,
                     0.2 + 0.1 * int(rng() % 4), rng() % 4 ? 0 : 0.1};
            }
            for (int n = 4 + int(rng() % 9); n; n--) {
                const Place& p = places[rng() % 3];
                Material m;
                m.texture = rng() % 4, m.tex = holes, m.filter = rng() % 2;
                m.blend = int(rng() % 6), m.alpha = rng() % 3 ? 255 : int(rng() % 256);
                m.alpha_ref = !any_cut_out || rng() % 2 ? 0 : 1 + int(rng() % 255);
                m.depth_func = rng() % 3 ? int(rng() % 4) : DEPTH_LESS, m.depth_write = rng() % 4 && !(m.depth_func == DEPTH_ALWAYS && m.alpha_ref);
                m.clip_w = 32 * (tile % TILES_X) + 32, m.clip_h = 32 * (tile / TILES_X) + 32;
                double x = 32 * (tile % TILES_X) + p.x, y = 32 * (tile / TILES_X) + p.y, r = rng() % 256, g = rng() % 256, b = rng() % 256;
                submit(pb, {x, y, p.z, r, g, b, 0, 0}, {x + p.w, y, p.z + p.slope, g, b, r, 16, 0}, {x, y + p.h, p.z, b, r, g, 0, 16}, rng() % 5 != 0, m);
            }
        }
        CHECK(pb.size() <= size_t(MAX_TRIANGLES), "%zu triangles", pb.size());
        Stats s;
        Frame a = render(pb, world, &s), b = immediate(pb, world);
        long differ = 0, first = -1;
        for (size_t i = 0; i < a.size(); i++)
            if (a[i] != b[i] && !differ++) first = long(i);
        CHECK(differ == 0, "round %d: %ld pixels are not immediate mode's, the first at %ld, %ld", round, differ, first % SCREEN_W, first / SCREEN_W);
        // The look before shading: each pixel in its turn, a number of pixels before it, and any number from one pixel to
        // the next (the hardware's is not the same twice). No image may change, and what is left out may only
        // be what would not have been drawn.
        for (int way = 0; way < 4; way++) {
            Stats l;
            std::mt19937 when(unsigned(round * 4 + way));
            l.shade.look = [&](int, size_t) { return way < 3 ? std::array{0, 40, 150}[size_t(way)] : when() % 4 ? int(when() % 300) : Shade::LOOK_NO; };
            Frame c = render(pb, world, &l);
            const Shade &x = l.shade, &y = s.shade;
            long other = 0;
            for (size_t i = 0; i < c.size(); i++) other += c[i] != b[i];
            CHECK(other == 0 && x.skipped_wrong == 0, "round %d, look %d: %ld pixels are not immediate mode's, %llu left out wrongly", round, way, other,
                  (unsigned long long)x.skipped_wrong);
            CHECK(x.fragments + x.fragments_skipped == y.fragments &&
                      x.fragments_clear + x.fragments_hidden + x.fragments_skipped == y.fragments_clear + y.fragments_hidden && x.fragments_behind == y.fragments_behind,
                  "round %d, look %d: the pixels do not add up", round, way);
            CHECK(way ? x.fragments_skipped <= y.fragments_behind : x.fragments_skipped == y.fragments_behind, "round %d, look %d: %llu left out of %llu", round, way,
                  (unsigned long long)x.fragments_skipped, (unsigned long long)y.fragments_behind);
            skipped[way] += x.fragments_skipped;
        }
        behind += s.shade.fragments_behind;
        if (!any_cut_out) CHECK(s.shade.fragments_behind == 0, "round %d: %llu pixels could be left out, without a cut-out", round, (unsigned long long)s.shade.fragments_behind);
        if (!any_cut_out) plain_hidden += long(s.shade.fragments_hidden + s.shade.fragments_clear);
        shaded += s.shade.fragments, clear += s.shade.fragments_clear, hidden += s.shade.fragments_hidden, blocks_hidden += s.hsr.blocks_hidden;
        tiles += TILES;
    }
    CHECK(plain_hidden == 0, "without a cut-out %ld pixels fail at the end", plain_hidden);
    CHECK(clear > 100000 && hidden > 100000 && blocks_hidden > 1000, "%llu not there, %llu hidden, %llu blocks left out: too few to say anything",
          (unsigned long long)clear, (unsigned long long)hidden, (unsigned long long)blocks_hidden);

    CHECK(behind > 100000 && skipped[1] > 50000 && skipped[2] > 20000 && skipped[3] > 20000 && skipped[1] > skipped[2], "left out %llu, %llu, %llu, %llu of %llu",
          (unsigned long long)skipped[0], (unsigned long long)skipped[1], (unsigned long long)skipped[2], (unsigned long long)skipped[3], (unsigned long long)behind);

    // 2. The reference, to the unit: a pixel of alpha a is there if a >= ref, and leaves nothing, not even a depth, if not.
    for (int ref : {0, 1, 2, 127, 128, 254, 255})
        for (int alpha : {0, 1, 2, 126, 127, 128, 253, 254, 255})
            for (int blend = 0; blend < 6; blend++) {
                World w;
                w.background = 0;
                SourceLog log;
                log_sources(&log);
                std::vector<Record> pb;
                Material m;
                m.blend = blend, m.alpha = alpha, m.alpha_ref = ref, m.dither = false;
                submit(pb, {0, 0, 0.3, 255, 0, 0}, {60, 0, 0.3, 255, 0, 0}, {0, 60, 0.3, 255, 0, 0}, true, m);
                Material behind;
                behind.dither = false;
                submit(pb, {0, 0, 0.6, 0, 0, 255}, {60, 0, 0.6, 0, 0, 255}, {0, 60, 0.6, 0, 0, 255}, true, behind);
                log_sources(nullptr);
                IndexedFrame f = build_indexed(pb, log);
                bool blue = render_indexed(IndexedFrame::unpack(f.pack()), w)[10 * SCREEN_W + 10] == 0x001F;
                CHECK(blue == (alpha < ref), "alpha %d, reference %d, blend %d: what is behind is%s seen", alpha, ref, blend, blue ? "" : " not");
            }

    // 3. "leaves", through the board's format, with something left out; the limits.
    World scene;
    SourceLog log;
    log_sources(&log);
    auto pb = find_scene("leaves")->make(1, scene);
    log_sources(nullptr);
    IndexedFrame f = build_indexed(pb, log);
    CHECK(f.fits(), "leaves does not fit a frame: %zu vertices, %zu materials", f.vertices.size(), f.materials.size());
    Frame image = render_indexed(f, scene);
    CHECK(image == render_indexed(IndexedFrame::unpack(f.pack()), scene), "leaves, packed and unpacked");
    auto differ = [&](auto&& change) {
        IndexedFrame g = f;
        for (IndexedMaterial& m : g.materials) change(m);
        Frame other = render_indexed(g, scene);
        long n = 0;
        for (size_t i = 0; i < image.size(); i++) n += image[i] != other[i];
        return n;
    };
    CHECK(differ([](IndexedMaterial& m) { m.alpha_ref = 0; }) > 20000, "the alpha test changes little");
    CHECK(differ([](IndexedMaterial& m) { if (m.alpha_ref) m.alpha_ref = m.alpha_ref ^ 128; }) > 20000, "the reference changes little");
    CHECK(differ([](IndexedMaterial& m) { if (m.alpha_ref) m.no_write = true; }) > 20000, "the leaves' depth write changes little");
    // Opaque triangles take no notice of a reference.
    std::set<int> over_it;
    for (uint16_t e : f.entries)
        if (e & ENTRY_TRANSLUCENT) over_it.insert(f.triangles[e & 0xFFF].material);
    IndexedFrame solid = f;
    int given = 0;
    for (size_t i = 0; i < solid.materials.size(); i++)
        if (!over_it.count(int(i)) && solid.materials[i].depth_func != DEPTH_ALWAYS) solid.materials[i].alpha_ref = 255, solid.materials[i].alpha = 0, given++;
    CHECK(given > 3 && image == render_indexed(solid, scene), "a reference on %d opaque materials changes the image", given);
    for (int func = 0; func < 4; func++)
        for (int write = 0; write < 2; write++)
            for (int ref : {-1, 0, 1, 255, 256}) {
                IndexedFrame g = f;
                g.materials[0].depth_func = func, g.materials[0].no_write = !write, g.materials[0].alpha_ref = ref;
                bool want = ref >= 0 && ref < 256 && !(ref && write && func == DEPTH_ALWAYS);
                CHECK(g.fits() == want, "function %d, depth write %d, reference %d: fits() is %d", func, write, ref, g.fits());
            }
    std::printf("alpha test: %ld tiles as immediate mode has them; of %llu pixels shaded %llu not there, %llu hidden by a cut-out; left out by looking first %llu, 40 pixels late %llu, 150 late %llu; leaves: %zu materials\n", tiles,
                (unsigned long long)shaded, (unsigned long long)clear, (unsigned long long)hidden, (unsigned long long)skipped[0], (unsigned long long)skipped[1],
                (unsigned long long)skipped[2], f.materials.size());
}

// The texture cache's rule: of a set's two blocks the one filled longer ago goes, used since or not. And a lookup of two
// levels has all its texels at the end, whatever its blocks push out.
void test_cache() {
    std::mt19937 rng(5);
    long fetched = 0, uses = 0, twice = 0;
    for (int round = 0; round < 40; round++) {
        const uint32_t sets = 8;
        TexCache cache(64, int(sets), 2);
        std::vector<std::vector<uint32_t>> plain(sets);      // filled last at the end
        for (int i = 0; i < 2000; i++) {
            // Of each level up to four blocks side by side, whose numbers differ in the lowest two bits; one level or two.
            uint32_t addr[8];
            int count = 0;
            for (int level = 0; level < (round & 1 ? 2 : 1); level++) {
                uint32_t near = uint32_t(rng() % (5 * sets)) & ~3u;
                for (uint32_t quarter = 0; quarter < 4; quarter++)
                    if (rng() % 4) addr[count++] = (near + uint32_t(rng() % 4)) * 64 + uint32_t(rng() % 16) * 4 + quarter;
            }
            uint64_t want = 0;
            for (bool all = false; !all;) {
                all = true;
                for (int k = 0; k < count && all; k++) {
                    uint32_t b = addr[k] / 64;
                    auto& set = plain[b % sets];
                    if (std::find(set.begin(), set.end(), b) != set.end()) continue;
                    if (set.size() == 2) set.erase(set.begin());
                    set.push_back(b), want++, all = false;
                }
            }
            uint64_t before = cache.fetched;
            cache.use(addr, count);
            CHECK(cache.fetched - before == want, "round %d, lookup %d: %d fetched, not %d", round, i, int(cache.fetched - before), int(want));
            for (int k = 0; k < count; k++) CHECK(cache.has(addr[k]), "round %d, lookup %d: a block it needs is not there at its end", round, i);
            fetched += long(want), uses++;
        }
        twice += long(cache.twice);
    }
    CHECK(twice > 100, "no lookup whose blocks push each other out: %ld", twice);
    auto count = [](std::initializer_list<int> list) {      // blocks, all of one set
        TexCache cache(64, 4, 2);
        for (int block : list) cache.use(uint32_t(block) * 4 * 64);
        return int(cache.fetched);
    };
    CHECK(count({1, 2, 1, 2}) == 2, "two blocks do not both stay");
    CHECK(count({1, 2, 1, 3, 2}) == 3, "the one filled last went");
    CHECK(count({1, 2, 1, 3, 1}) == 4, "the one filled longer ago stayed, since it was used");
    {
        TexCache cache(64, 4, 2);
        uint32_t first[] = {1 * 4 * 64, 2 * 4 * 64 + 1}, second[] = {1 * 4 * 64, 3 * 4 * 64};
        cache.use(first, 2), cache.use(second, 2);           // 3 pushes out 1, which the same lookup needs: again
        CHECK(cache.fetched == 4 && cache.twice == 1, "two levels in one set: %d fetched, %d twice", int(cache.fetched), int(cache.twice));
    }
    TexCache one(64, 4);
    for (int i = 0; i < 6; i++) one.use(uint32_t(i & 1) * 4 * 64);
    CHECK(one.fetched == 6, "one block in a set: %d fetched", int(one.fetched));
    std::printf("texture cache: %ld lookups, %ld blocks fetched, %ld of them again in the same lookup\n", uses, fetched, twice);
}

// The graphics API (sw/pvr/gpu.hpp).
void test_gpu() {
    gpu::Device device;
    auto texels = [](int k) {
        std::vector<uint16_t> t;
        for (int i = 0; i < 64 * 64; i++) t.push_back(uint16_t((i * 2654435761u + unsigned(k) * 40503u) >> 13));
        return t;
    };
    const Texture one = device.create_texture(6, 6, true, texels(1)), two = device.create_texture(6, 6, true, texels(2));
    const gpu::Camera camera{.eye = {0, 0, 0}};
    auto image = [&](const IndexedFrame& frame) {
        Lists lists;
        const std::vector<Record> records = board_records(frame, &lists);
        return render(records, device.resources(), nullptr, &lists);
    };
    Material plain;
    plain.texture = true, plain.tex = one, plain.persp_color = true;

    // A grid whose polygons name shared vertices is the picture of the same polygons with vertices of their own, and sends no more vertices.
    // It reaches beyond the screen on all sides and behind the eye.
    std::vector<gpu::Vertex> grid, own;
    std::vector<uint16_t> named, counted;
    for (int j = 0; j <= 8; j++)
        for (int i = 0; i <= 8; i++)
            grid.push_back({{(i - 4) * 1.7, -1.0 + 0.1 * ((i * j) % 3), -3.0 + 2.5 * j}, {40.0 * i, 30.0 * j, 128}, 255.0 * ((i + j) % 2), 40.0 * i, 40.0 * j, 30.0 * j, 20.0 * i});
    for (int j = 0; j < 8; j++)
        for (int i = 0; i < 8; i++)
            for (int k : {0, 1, 10, 0, 10, 9}) named.push_back(uint16_t(j * 9 + i + k));
    for (uint16_t n : named) counted.push_back(uint16_t(own.size())), own.push_back(grid[n]);
    const gpu::Pipeline textured = device.create_pipeline({.material = plain});
    gpu::CommandList shared, separate;
    for (gpu::CommandList* list : {&shared, &separate}) list->set_camera(camera), list->set_pipeline(textured);
    shared.draw_indexed(grid, named), separate.draw_indexed(own, counted);
    const IndexedFrame a = device.submit({&shared});
    CHECK(device.stats().draws == 1 && device.stats().vertices == 81 && device.stats().polygons == 128, "the draw is counted");
    CHECK(device.stats().culled > 0 && a.triangles.size() > 60, "some of the grid is behind the eye, and most is seen");
    CHECK(a.vertices.size() < 2 * a.triangles.size(), "%zu vertices for %zu triangles: not shared", a.vertices.size(), a.triangles.size());
    const Frame right = image(a);
    CHECK(a.pack() == device.submit({&separate}).pack(), "shared vertices are another frame than separate ones");
    CHECK(a.pack() == device.submit({&shared}).pack(), "a list submitted again is another frame");

    // The model matrix and the camera undo each other.
    gpu::CommandList moved;
    gpu::Camera there = camera;
    there.eye = {8, -4, 16};
    moved.set_camera(there), moved.set_model({.at = {8, -4, 16}}), moved.set_pipeline(textured), moved.draw_indexed(grid, named);
    CHECK(image(device.submit({&moved})) == right, "moved with the camera, it is another picture");

    // Two textures mixed by the vertex alpha: where only one is seen it is drawn alone, and the picture is that of both.
    Material mixed = plain, over = plain;
    over.tex = two, over.blend = BLEND_ALPHA, over.no_tex_alpha = true, over.pair = 1;
    mixed.second = std::make_shared<const Material>(over), mixed.color_last = true, mixed.combine = COMBINE_MODULATE2;
    over.wrap_u = WRAP_MIRROR;       // looked up in another way: then it has to stay
    Material unlike = mixed;
    unlike.second = std::make_shared<const Material>(over);
    std::vector<gpu::Vertex> steps = grid;
    for (size_t n = 0; n < steps.size(); n++) steps[n].alpha = n % 9 < 3 ? 0 : n % 9 < 6 ? 255 : 100;
    gpu::CommandList mix_list, unlike_list;
    for (auto [list, m] : {std::pair{&mix_list, &mixed}, {&unlike_list, &unlike}})
        list->set_camera(camera), list->set_pipeline(device.create_pipeline({.material = *m})), list->draw_indexed(steps, named);
    device.submit({&mix_list});
    CHECK(device.stats().second_dropped > 20 && device.stats().second_dropped < 100, "%zu polygons drawn with one of two textures", device.stats().second_dropped);
    // The same triangles once with both textures and once as the device drew them; which of the two is left (0, 1), and how many pixels differ.
    auto differ = [&](gpu::CommandList& list, int side) {
        device.submit({&list});
        const std::vector<Source> drawn = device.triangles();
        std::vector<Source> full = drawn;
        std::vector<const Source*> few, both;
        for (size_t n = 0; n < drawn.size(); n++) {
            const FixedVertex* v = drawn[n].v;
            if (v[0].a != 255 * side || v[1].a != 255 * side || v[2].a != 255 * side) continue;
            CHECK(!drawn[n].material.second, "both textures where one is seen");
            full[n].material = mixed;
            few.push_back(&drawn[n]), both.push_back(&full[n]);
            if (side) for (FixedVertex& c : full[n].v) c.uw2 = c.uw, c.vw2 = c.vw;      // (the device has put the second pair in the first's place)
        }
        CHECK(few.size() >= 2, "no triangles to compare");
        const Frame x = image(build_indexed(few)), y = image(build_indexed(both));
        long other = 0, seen = 0;
        for (size_t n = 0; n < x.size(); n++) other += x[n] != y[n], seen += x[n] != device.resources().background;
        return std::pair{other, seen};
    };
    // Where the first is left: no pixel. Where the second is, its coordinates have become those of the first pair, which have four bits more. That is likely why with
    // noise for a texture some pixels differ: none do where a square looks straight at the eye and both pairs are exact.
    CHECK(differ(mix_list, 0).first == 0, "the first texture alone is another picture");
    const auto [other, seen] = differ(mix_list, 1);
    CHECK(other < seen / 20, "%ld of %ld pixels differ where the second texture is drawn alone", other, seen);
    std::vector<gpu::Vertex> facing;
    for (int k = 0; k < 4; k++) facing.push_back({{k == 1 || k == 2 ? 1.0 : -1.0, k > 1 ? 1.0 : -1.0, 4}, {128, 128, 128}, 255, 0, 0, k == 1 || k == 2 ? 64.0 : 0.0, k > 1 ? 64.0 : 0.0});
    gpu::CommandList straight;
    straight.set_camera(camera), straight.set_pipeline(device.create_pipeline({.material = mixed}));
    straight.draw_indexed(facing, std::vector<uint16_t>{0, 1, 2, 3}, 4);
    CHECK(differ(straight, 1).first == 0, "the second texture alone is another picture, and seen straight on");
    device.submit({&unlike_list});
    CHECK(device.stats().second_dropped == 0, "a texture looked up in another way was dropped");

    // Culling: counterclockwise is the front.
    const std::vector<gpu::Vertex> square{{{-1, -1, 4}}, {{1, -1, 4}}, {{1, 1, 4}}, {{-1, 1, 4}}};
    const std::vector<uint16_t> front{0, 1, 2, 3}, back{3, 2, 1, 0};
    for (gpu::Cull cull : {gpu::Cull::none, gpu::Cull::back, gpu::Cull::front})
        for (bool turned : {false, true}) {
            gpu::CommandList list;
            list.set_camera(camera), list.set_pipeline(device.create_pipeline({.material = plain, .cull = cull}));
            list.draw_indexed(square, turned ? back : front, 4);
            const bool seen = cull == gpu::Cull::none || (cull == gpu::Cull::back) != turned;
            CHECK(device.submit({&list}).triangles.size() == (seen ? 2u : 0u), "culling %d of a square %s", int(cull), turned ? "from behind" : "from before");
        }

    // What is not a draw, or not a frame, is said.
    auto throws = [&](auto what, auto call) {
        try {
            call();
        } catch (const decltype(what)&) {
            return true;
        } catch (...) {
        }
        return false;
    };
    gpu::CommandList bare;
    CHECK(throws(std::logic_error(""), [&] { bare.draw_indexed(square, front, 4); }), "a draw without a pipeline");
    bare.set_pipeline(textured), bare.set_camera(camera);
    CHECK(throws(std::out_of_range(""), [&] { bare.draw_indexed(std::span(square).first(3), front, 4); }), "an index beyond the vertices");
    CHECK(throws(std::invalid_argument(""), [&] { bare.draw_indexed(square, front, 3); }), "indices that are not whole triangles");
    for (int n = 0; n < 2048; n++) bare.draw_indexed(square, front, 4);
    CHECK(throws(gpu::FrameTooLarge(""), [&] { device.submit({&bare}); }), "4,096 triangles are too many");
    std::printf("graphics API: %zu triangles, %zu vertices from 81; the second of two textures alone: %ld of %ld pixels differ, the first alone: none\n", a.triangles.size(), a.vertices.size(), other, seen);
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
    test_indexed();
    test_modes();
    test_fixed_level();
    test_two_textures();
    test_combine();
    test_perspective_colour();
    test_glass();
    test_batches();
    test_texture_alpha();
    test_alpha_test();
    test_cache();
    test_gpu();
    std::printf(failures ? "%d FAILED\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
