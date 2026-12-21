// The reference model's command line.
//
//   pvr_ref list                         the scenes
//   pvr_ref run SCENE [-s SEED] [-o FILE.ppm]
//                                        draws the scene, prints what it cost
//   pvr_ref export SCENE [-s SEED] -o FILE
//                                        the scene as the board takes it (sw/host/hostlink.py render):
//                                        textures, both records of each triangle, fog, and the image
//                                        and counters that are right
//   pvr_ref frames SCENE FIRST COUNT -o FILE
//                                        COUNT frames of a scene that moves with its seed (demo), seeds
//                                        FIRST, FIRST + 1, ...: for hostlink.py play
//   pvr_ref test [VECTORS]               the model's own checks (test.cpp); VECTORS is
//                                        golden/pixel_vectors.txt, found by itself from the repository's top
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <numeric>
#include <string>

#include "pipeline.hpp"
#include "scenes.hpp"

int run_tests(const std::string& golden);

namespace {

using namespace pvr;


void write_ppm(const std::string& path, const Frame& frame) {
    std::ofstream out(path, std::ios::binary);
    out << "P6\n" << SCREEN_W << " " << SCREEN_H << "\n255\n";
    for (uint16_t c : frame) {
        int r = c >> 11, g = (c >> 5) & 0x3F, b = c & 0x1F;
        const char rgb[3] = {char(r << 3 | r >> 2), char(g << 2 | g >> 4), char(b << 3 | b >> 2)};
        out.write(rgb, 3);
    }
}

struct Spread {
    int min, median, p99, max;
    double mean;
};

Spread spread(std::array<int, TILES> v) {
    std::sort(v.begin(), v.end());
    return {v.front(), v[TILES / 2], v[TILES * 99 / 100], v.back(), std::accumulate(v.begin(), v.end(), 0.0) / TILES};
}

void print_spread(const char* what, const std::array<int, TILES>& v) {
    Spread s = spread(v);
    std::printf("  %-34s least %5d  middle %5d  mean %8.1f  99%% %5d  most %5d\n", what, s.min, s.median, s.mean, s.p99, s.max);
}

int run(const Scene& scene, unsigned seed, const std::string& out) {
    World world;
    auto pb = scene.make(seed, world);
    Stats s;
    Frame frame = render(pb, world, &s);
    bool same = frame == immediate(pb, world);

    const double pixels = SCREEN_W * SCREEN_H;
    std::printf("%s (seed %u): %s\n", scene.name.c_str(), seed, scene.what.c_str());
    std::printf("  triangles %d, list entries %llu (%.2f tiles a triangle)\n", s.triangles,
                (unsigned long long)s.binner.entries, s.triangles ? double(s.binner.entries) / s.triangles : 0.0);
    print_spread("opaque triangles a tile", s.list_length);
    print_spread("of them with a visible pixel", s.visible);
    print_spread("Pass 2A clocks a tile", s.hsr_clocks);
    std::printf("  pixels inside a triangle %.2f a screen pixel, nearer than before %.2f, background %.1f%%\n",
                s.hsr.pixels_inside / pixels, s.hsr.pixels_won / pixels, 100.0 * s.pixels_background / pixels);
    std::printf("  quads visited %llu, with a pixel inside %llu (%.0f%%); %.2f pixels inside a quad visited\n",
                (unsigned long long)s.hsr.quads, (unsigned long long)s.hsr.quads_hit,
                s.hsr.quads ? 100.0 * s.hsr.quads_hit / s.hsr.quads : 0.0,
                s.hsr.quads ? double(s.hsr.pixels_inside) / s.hsr.quads : 0.0);
    std::printf("  memory words read: binner %llu, Pass 2A %llu\n", (unsigned long long)s.binner.words_read,
                (unsigned long long)s.hsr.words_read);
    std::printf("  list entries with a visible pixel %llu (%.0f%%)\n", (unsigned long long)s.visible_entries,
                s.binner.entries ? 100.0 * s.visible_entries / s.binner.entries : 0.0);
    {
        const Shade& sh = s.shade;
        std::printf("  Pass 2B clocks a tile, way A (walk each visible triangle's box): %.0f = %.1f fetches + %.0f pixels\n",
                    double(sh.a_fetches * SHADE_FETCH_CLOCKS + sh.a_pixels) / TILES, double(sh.a_fetches) / TILES,
                    double(sh.a_pixels) / TILES);
        std::printf("  Pass 2B clocks a tile, way B (1,024 pixels + fetches), record cache of");
        for (int k = 0; k < Shade::RECORD_CACHES; k++)
            std::printf(" %d: %.0f (%.1f fetches)%s", Shade::RECORD_CACHE_SIZE[k],
                        1024 + double(sh.b_fetches[k] * SHADE_FETCH_CLOCKS) / TILES, double(sh.b_fetches[k]) / TILES,
                        k + 1 < Shade::RECORD_CACHES ? "," : "\n");
    }
    if (s.shade.textured_pixels) {
        std::printf("  textured pixels %llu; texture cache, words fetched a frame (blocks):", (unsigned long long)s.shade.textured_pixels);
        for (const TexCache& c : s.shade.caches)
            std::printf(" %d x %d words: %llu (%llu)%s", c.sets, c.block, (unsigned long long)(c.fetched * uint64_t(c.block)),
                        (unsigned long long)c.fetched, &c == &s.shade.caches.back() ? "\n" : ",");
        std::printf("  texels looked up %llu, %.2f a textured pixel\n", (unsigned long long)s.shade.caches[0].looked,
                    double(s.shade.caches[0].looked) / s.shade.textured_pixels);
    }
    std::printf("  SDRAM row changes fetching, record of 64 / 32 / 16 words: Pass 2A %llu / %llu / %llu, Pass 2B %llu / %llu / %llu\n",
                (unsigned long long)s.hsr_row_changes[0], (unsigned long long)s.hsr_row_changes[1],
                (unsigned long long)s.hsr_row_changes[2], (unsigned long long)s.shade_row_changes[0],
                (unsigned long long)s.shade_row_changes[1], (unsigned long long)s.shade_row_changes[2]);
    std::printf("  the passes and immediate mode: %s\n", same ? "same image" : "DIFFERENT IMAGES");
    if (!out.empty()) write_ppm(out, frame);
    return same ? 0 : 1;
}

// The scene for the board. All numbers little-endian:
//   "PVRS", u32 version (2)
//   u32 triangles, background, fog colour, quads, shading records fetched, texture words,
//       passes into textures before the frame
//   64 bytes: the fog table
//   u16 x texture words: memory from word 0
//   u16 x 32 a triangle: geometry records;  u16 x 64 a triangle: shading records
//   u16 x 640 x 480: the image
//   for each pass: u32 the texture's address, log2 of its width, of its height, triangles,
//                  quads, shading records fetched; then its records as above
//   u16 x texture words: the memory from word 0 after the passes
int export_scene(const Scene& scene, unsigned seed, const std::string& path) {
    World world;
    auto pb = scene.make(seed, world);
    Stats s;
    Frame frame = render(pb, world, &s);
    std::ofstream out(path, std::ios::binary);
    auto u32 = [&](uint32_t v) { out.put(char(v)).put(char(v >> 8)).put(char(v >> 16)).put(char(v >> 24)); };
    auto u16 = [&](uint32_t v) { out.put(char(v)).put(char(v >> 8)); };
    out << "PVRS";
    u32(2);
    u32(uint32_t(pb.size()));
    u32(world.background);
    u32(world.fog_colour);
    u32(uint32_t(s.hsr.quads));
    u32(uint32_t(s.shade.hw_fetches));
    u32(uint32_t(world.mem.size()));
    u32(uint32_t(world.before.size()));
    for (int i = 0; i < 64; i++) out.put(char(world.fog[i]));
    for (uint16_t w : world.mem) u16(w);
    auto records = [&](const std::vector<Record>& list) {
        for (const Record& r : list)
            for (int i = 0; i < 16; i++) u16(r.geom[i]), u16(r.geom[i] >> 16);
        for (const Record& r : list)
            for (int i = 0; i < 32; i++) u16(r.shade[i]), u16(r.shade[i] >> 16);
    };
    records(pb);
    for (uint16_t c : frame) u16(c);
    World drawn = world;
    for (const Pass& pass : world.before) {
        Stats ps;
        draw_into(pass.records, drawn, pass.target, &ps);
        u32(pass.target.base), u32(uint32_t(pass.target.nu)), u32(uint32_t(pass.target.nv)), u32(uint32_t(pass.records.size()));
        u32(uint32_t(ps.hsr.quads)), u32(uint32_t(ps.shade.hw_fetches));
        records(pass.records);
    }
    for (size_t a = 0; a < world.mem.size(); a++) u16(drawn.mem[a]);
    std::printf("%s (seed %u): %zu triangles, %zu texture words, to %s\n", scene.name.c_str(), seed, pb.size(),
                world.mem.size(), path.c_str());
    return out ? 0 : 1;
}

// Frames of a moving scene for the board, to be put into its memory all at
// once. All numbers little-endian:
//   "PVRM", u32 version (1)
//   u32 frames, background, fog colour, texture words
//   64 bytes: the fog table
//   u16 x texture words (the same for every frame)
//   for each frame: u32 triangles, quads, shading records fetched;
//                   u16 x 32 a triangle: geometry records;  u16 x 64 a triangle: shading records
//   u16 x 640 x 480, twice: the first frame's image and the last's
int export_frames(const Scene& scene, unsigned first, unsigned count, const std::string& path) {
    std::ofstream out(path, std::ios::binary);
    auto u32 = [&](uint32_t v) { out.put(char(v)).put(char(v >> 8)).put(char(v >> 16)).put(char(v >> 24)); };
    auto u16 = [&](uint32_t v) { out.put(char(v)).put(char(v >> 8)); };
    World world0;
    Frame first_image, last_image;
    size_t triangles = 0;
    for (unsigned n = 0; n < count; n++) {
        World world;
        auto pb = scene.make(first + n, world);
        if (n == 0) {
            world0 = world;
            out << "PVRM";
            u32(1), u32(count), u32(world.background), u32(world.fog_colour), u32(uint32_t(world.mem.size()));
            for (int i = 0; i < 64; i++) out.put(char(world.fog[i]));
            for (uint16_t w : world.mem) u16(w);
        } else if (world.mem != world0.mem || world.fog != world0.fog || world.background != world0.background ||
                   world.fog_colour != world0.fog_colour) {
            std::fprintf(stderr, "frames: frame %u has other textures or fog than the first\n", n);
            return 1;
        }
        Stats s;
        Frame frame = render(pb, world, &s);
        if (n == 0) first_image = frame;
        if (n == count - 1) last_image = frame;
        u32(uint32_t(pb.size())), u32(uint32_t(s.hsr.quads)), u32(uint32_t(s.shade.hw_fetches));
        for (const Record& r : pb)
            for (int i = 0; i < 16; i++) u16(r.geom[i]), u16(r.geom[i] >> 16);
        for (const Record& r : pb)
            for (int i = 0; i < 32; i++) u16(r.shade[i]), u16(r.shade[i] >> 16);
        triangles += pb.size();
    }
    for (uint16_t c : first_image) u16(c);
    for (uint16_t c : last_image) u16(c);
    std::printf("%s: %u frames from %u, %.1f triangles a frame, %zu texture words, to %s\n", scene.name.c_str(), count, first,
                double(triangles) / count, world0.mem.size(), path.c_str());
    return out ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
    std::string cmd = argc > 1 ? argv[1] : "";
    if (cmd == "list") {
        for (const auto& s : scenes()) std::printf("%-8s %s\n", s.name.c_str(), s.what.c_str());
        return 0;
    }
    if (cmd == "test") return run_tests(argc > 2 ? argv[2] : "sim/ref_model/golden/pixel_vectors.txt");
    if (cmd == "frames" && argc > 6 && std::string(argv[5]) == "-o") {
        const Scene* scene = find_scene(argv[2]);
        if (!scene) {
            std::fprintf(stderr, "frames: no scene '%s'\n", argv[2]);
            return 2;
        }
        return export_frames(*scene, unsigned(std::strtoul(argv[3], nullptr, 0)), unsigned(std::strtoul(argv[4], nullptr, 0)), argv[6]);
    }
    if (cmd == "export" && argc > 2) {
        unsigned seed = 1;
        std::string out;
        for (int i = 3; i + 1 < argc; i += 2) {
            std::string opt = argv[i];
            if (opt == "-s") seed = unsigned(std::strtoul(argv[i + 1], nullptr, 0));
            if (opt == "-o") out = argv[i + 1];
        }
        const Scene* scene = find_scene(argv[2]);
        if (!scene || out.empty()) {
            std::fprintf(stderr, "export: a scene of `pvr_ref list` and -o FILE\n");
            return 2;
        }
        return export_scene(*scene, seed, out);
    }
    if (cmd == "run" && argc > 2) {
        unsigned seed = 1;
        std::string out;
        for (int i = 3; i + 1 < argc; i += 2) {
            std::string opt = argv[i];
            if (opt == "-s") seed = unsigned(std::strtoul(argv[i + 1], nullptr, 0));
            if (opt == "-o") out = argv[i + 1];
        }
        int failed = 0;
        for (const auto& s : scenes())
            if (s.name == argv[2] || std::string(argv[2]) == "all") failed |= run(s, seed, out);
        if (std::string(argv[2]) != "all" && !find_scene(argv[2])) {
            std::fprintf(stderr, "no scene '%s' (pvr_ref list)\n", argv[2]);
            return 2;
        }
        return failed;
    }
    std::fprintf(stderr, "usage: pvr_ref list | run SCENE|all [-s SEED] [-o FILE.ppm] | export SCENE [-s SEED] -o FILE | frames SCENE FIRST COUNT -o FILE | test\n");
    return 2;
}
