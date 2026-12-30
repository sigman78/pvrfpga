// The reference model's command line.
//
//   pvr_ref list                         the scenes
//   pvr_ref run SCENE [-s SEED] [-o FILE.ppm]
//                                        draws the scene, prints what it cost
//   pvr_ref indexed SCENE [-s SEED] [-o FILE.ppm]
//                                        the same through the board's format (indexed.hpp), against the scene drawn
//                                        from the PC's records: sizes, set-ups, counts, how far they are apart
//   pvr_ref draw FILE [-o FILE.ppm]      draws frames that a program has written (sw/host/refmodel.py)
//   pvr_ref export SCENE [-s SEED] -o FILE
//                                        the scene as the board takes it (sw/host/hostlink.py render):
//                                        textures, the frame (indexed.hpp), fog, and the image
//                                        and counters that are right
//   pvr_ref frames SCENE FIRST COUNT -o FILE
//                                        COUNT frames of a scene that moves with its seed (demo), seeds
//                                        FIRST, FIRST + 1, ...: for hostlink.py play
//   pvr_ref test [VECTORS]               the model's own checks (test.cpp); VECTORS is
//                                        golden/pixel_vectors.txt, found by itself from the repository's top
#include <sstream>
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <future>
#include <numeric>
#include <set>
#include <string>
#include <thread>

#include "indexed.hpp"
#include "pipeline.hpp"
#include "scenes.hpp"
#include "setup.hpp"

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
    if (s.shade.fragments)
        std::printf("  translucent pixels shaded %llu (%.2f a screen pixel), of them not there by the alpha test %llu, hidden by a cut-out %llu; behind one, whether there or not, %llu\n",
                    (unsigned long long)s.shade.fragments, s.shade.fragments / pixels, (unsigned long long)s.shade.fragments_clear,
                    (unsigned long long)s.shade.fragments_hidden, (unsigned long long)s.shade.fragments_behind);
    if (s.shade.textured_pixels) {
        std::printf("  textured pixels %llu; texture cache, words fetched a frame (blocks):", (unsigned long long)s.shade.textured_pixels);
        for (const TexCache& c : s.shade.caches)
            std::printf(" %d x %d words%s: %llu (%llu)%s", c.sets * c.ways, c.block, c.ways == 2 ? " in two ways" : "", (unsigned long long)(c.fetched * uint64_t(c.block)),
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

// The scene as a frame of vertices, triangles and lists (indexed.hpp), set up as the board is to: what it costs,
// and how far its image is from the one drawn from the PC's records.
int run_indexed(const Scene& scene, unsigned seed, const std::string& out) {
    World world;
    SourceLog log;
    log_sources(&log);
    auto pb = scene.make(seed, world);
    log_sources(nullptr);
    Stats old_stats;
    Frame old_image = render(pb, world, &old_stats);

    IndexedFrame frame = build_indexed(pb, log);
    IndexedFrame boxes = build_indexed(pb, log, {.exact = false, .by_tile = true});
    IndexedFrame as_given = build_indexed(pb, log, {.exact = true, .by_tile = false});
    IndexedStats s, s_boxes, s_given;
    s.passes.study = true;
    Frame image = render_indexed(frame, world, &s, &pb);
    std::set<std::array<int, 3>> positions;
    for (const IndexedVertex& v : frame.vertices) positions.insert({v.x, v.y, v.z});
    bool same = image == render_indexed(boxes, world, &s_boxes) && image == render_indexed(as_given, world, &s_given);

    std::printf("%s (seed %u), indexed\n", scene.name.c_str(), seed);
    std::printf("  triangles %zu, vertices %zu (%.2f a triangle; %zu different positions), materials %zu%s\n", frame.triangles.size(),
                frame.vertices.size(), double(frame.vertices.size()) / double(frame.triangles.size()), positions.size(),
                frame.materials.size(),
                frame.fits() ? "" : "  BEYOND THE FORMAT'S LIMITS");
    std::printf("  the frame: %zu words (%zu bytes); as records: %zu bytes read by the passes\n", frame.words(), 2 * frame.words(),
                pb.size() * size_t(4 * (HSR_FIELDS + SHADE_FIELDS)));
    std::printf("  list entries: %llu by bounding box, %llu by the edge functions (%.1f%% fewer), %.2f a triangle\n",
                (unsigned long long)s_boxes.entries, (unsigned long long)s.entries,
                100.0 * double(s_boxes.entries - s.entries) / double(s_boxes.entries), double(s.entries) / double(frame.triangles.size()));
    std::printf("  quads visited: %llu by bounding box, %llu by the edge functions\n", (unsigned long long)s_boxes.passes.hsr.quads,
                (unsigned long long)s.passes.hsr.quads);
    std::printf("  the walk by blocks: %llu quads, %llu blocks looked at, %llu of them left out by depth\n",
                (unsigned long long)s.passes.hsr.quads, (unsigned long long)s.passes.hsr.blocks,
                (unsigned long long)s.passes.hsr.blocks_hidden);
    // Quads that other walks by blocks of 8 x 8 would visit (walk.hpp).
    for (const auto& [name, c] : {std::pair<const char*, const WalkCount&>{"as given", s.passes.walk.given},
                                  {"nearest first", s.passes.walk.sorted}}) {
        auto share = [&](uint64_t n) { return c.box ? 100.0 * double(n) / double(c.box) : 0.0; };
        std::printf("  walk, %-13s: box %llu; %llu blocks looked at; edges %llu (%.0f%%), and rows %llu (%.0f%%); "
                    "depth by whole blocks %llu (%.0f%%), exact %llu (%.0f%%)%s\n", name, (unsigned long long)c.box,
                    (unsigned long long)c.blocks, (unsigned long long)c.edges, share(c.edges), (unsigned long long)c.rows,
                    share(c.rows), (unsigned long long)c.cheap, share(c.cheap), (unsigned long long)c.exact, share(c.exact),
                    c.wrong ? "  A BLOCK LEFT OUT THAT HAD A PIXEL TO WIN" : "");
        if (c.wrong) std::printf("    %llu such blocks\n", (unsigned long long)c.wrong);
        if (name[0] == 'a') std::printf("    blocks whose depth plane is out of range at a corner, so not tested by depth: %llu (%.1f%%)\n",
                                        (unsigned long long)c.unsound, c.blocks ? 100.0 * double(c.unsound) / double(c.blocks) : 0.0);
    }
    print_spread("list entries a tile", s.passes.list_length);
    std::printf("  shading set-ups %llu (%.1f a tile); their vertices: %llu looked up, %llu different in a tile summed over the tiles, "
                "%llu different in the frame\n",
                (unsigned long long)s.shade_setups, double(s.shade_setups) / TILES, (unsigned long long)(3 * s.shade_setups),
                (unsigned long long)s.visible_vertices, (unsigned long long)s.vertices_used);
    std::printf("  vertex cache, attribute words fetched a frame (6 a vertex), vertices numbered by tile | as submitted:\n");
    for (size_t k = 0; k < s.caches.size(); k++)
        std::printf("    %3d lines of %d: %7llu | %7llu%s", s.caches[k].sets, s.caches[k].line,
                    (unsigned long long)(s.caches[k].lines_fetched * uint64_t(s.caches[k].line * ATTRIBUTE_WORDS)),
                    (unsigned long long)(s_given.caches[k].lines_fetched * uint64_t(s_given.caches[k].line * ATTRIBUTE_WORDS)),
                    k % 3 == 2 ? "\n" : "");
    std::printf("  planes at the other two vertices: depth off by %.3f units at most, %.4f on average",
                s.depth_error_max, s.depth_errors ? s.depth_error_sum / double(s.depth_errors) : 0.0);
    if (s.texel_errors)
        std::printf("; texture coordinates by %.4f texels at most, %.5f on average", s.texel_error_max,
                    s.texel_error_sum / double(s.texel_errors));
    std::printf("\n");
    if (s.lods)
        std::printf("  MIP level at a triangle's middle against the PC's: off by %d sixteenths of a level at most, %.2f on average\n", s.lod_off_max,
                    s.lod_off_sum / double(s.lods));

    long differ = 0, more = 0;
    for (size_t i = 0; i < image.size(); i++) {
        if (image[i] == old_image[i]) continue;
        differ++;
        int dr = std::abs((image[i] >> 11) - (old_image[i] >> 11)), dg = std::abs((image[i] >> 5 & 63) - (old_image[i] >> 5 & 63)),
            db = std::abs((image[i] & 31) - (old_image[i] & 31));
        more += dr > 1 || dg > 1 || db > 1;
    }
    std::printf("  against the image from records: %ld pixels differ (%.2f%%), %ld of them by more than one step of a channel\n",
                differ, 100.0 * double(differ) / double(image.size()), more);
    std::printf("  bounding-box lists and vertices as submitted: %s\n", same ? "same image" : "DIFFERENT IMAGES");
    if (!out.empty()) write_ppm(out, image);
    return same ? 0 : 1;
}

// A frame for the board (sim/ref_model/indexed.hpp): u32 words of the frame, u32 triangles, the frame's
// words. The records as the board sets them up and the lists as it takes them are handed back for the model.
template <class U32, class U16>
std::vector<Record> put_frame(const IndexedFrame& frame, Lists& lists, U32&& u32, U16&& u16) {
    std::vector<uint16_t> words = frame.pack();
    std::vector<Record> list = board_records(frame, &lists);
    u32(uint32_t(words.size())), u32(uint32_t(list.size()));
    for (uint16_t w : words) u16(w);
    return list;
}

// A scene's frame as the board takes it: its triangles cut to those that fit.
IndexedScene indexed_scene(const Scene& scene, unsigned seed, World& world, std::vector<Record>& pb) {
    SourceLog log;
    log_sources(&log);
    pb = scene.make(seed, world);
    log_sources(nullptr);
    size_t made = pb.size();
    IndexedScene indexed = build_indexed_scene(pb, world, log);
    if (pb.size() != made)
        std::printf("%s (seed %u): %zu triangles of %zu, the first that fit a frame\n", scene.name.c_str(), seed, pb.size(), made);
    return indexed;
}

// The scene for the board. All numbers little-endian:
//   "PVRS", u32 version (7)
//   u32 background, fog colour, quads, triangles set up for shading, translucent pixels that can be
//       left out before shading (if there are any, fewer triangles may be set up), texture words,
//       passes into textures before the frame
//   64 bytes: the fog table
//   u16 x texture words: memory from word 0
//   the frame (put_frame above)
//   u16 x 640 x 480: the image
//   for each pass: u32 the texture's address, log2 of its width, of its height,
//                  quads, triangles set up for shading, pixels that can be left out; then its frame as above
//   u16 x texture words: the memory from word 0 after the passes
int export_scene(const Scene& scene, unsigned seed, const std::string& path) {
    World world;
    std::vector<Record> made;
    IndexedScene indexed = indexed_scene(scene, seed, world, made);
    std::ofstream out(path, std::ios::binary);
    auto u32 = [&](uint32_t v) { out.put(char(v)).put(char(v >> 8)).put(char(v >> 16)).put(char(v >> 24)); };
    auto u16 = [&](uint32_t v) { out.put(char(v)).put(char(v >> 8)); };

    // The passes first, for the model: the frame's image is drawn with the textures they leave.
    World drawn = world;
    drawn.before.clear();
    std::ostringstream passes;
    {
        auto p32 = [&](uint32_t v) { passes.put(char(v)).put(char(v >> 8)).put(char(v >> 16)).put(char(v >> 24)); };
        for (const IndexedPass& pass : indexed.before) {
            // The counters are known only once the pass is drawn: its frame goes into a buffer of its own.
            std::ostringstream body;
            auto b32 = [&](uint32_t v) { body.put(char(v)).put(char(v >> 8)).put(char(v >> 16)).put(char(v >> 24)); };
            auto b16 = [&](uint32_t v) { body.put(char(v)).put(char(v >> 8)); };
            Lists lists;
            std::vector<Record> records = put_frame(pass.frame, lists, b32, b16);
            Stats ps;
            draw_into(records, drawn, pass.target, &ps, &lists);
            p32(pass.target.base), p32(uint32_t(pass.target.nu)), p32(uint32_t(pass.target.nv));
            p32(uint32_t(ps.hsr.quads)), p32(uint32_t(ps.shade.hw_fetches)), p32(uint32_t(ps.shade.fragments_behind));
            passes << body.str();
        }
    }
    std::ostringstream body;
    auto b32 = [&](uint32_t v) { body.put(char(v)).put(char(v >> 8)).put(char(v >> 16)).put(char(v >> 24)); };
    auto b16 = [&](uint32_t v) { body.put(char(v)).put(char(v >> 8)); };
    Lists lists;
    std::vector<Record> pb = put_frame(indexed.frame, lists, b32, b16);
    Stats s;
    Frame frame = render(pb, drawn, &s, &lists);

    out << "PVRS";
    u32(7);
    u32(world.background);
    u32(world.fog_colour);
    u32(uint32_t(s.hsr.quads));
    u32(uint32_t(s.shade.hw_fetches));
    u32(uint32_t(s.shade.fragments_behind));
    u32(uint32_t(world.mem.size()));
    u32(uint32_t(indexed.before.size()));
    for (int i = 0; i < 64; i++) out.put(char(world.fog[i]));
    for (uint16_t w : world.mem) u16(w);
    out << body.str();
    for (uint16_t c : frame) u16(c);
    out << passes.str();
    for (size_t a = 0; a < world.mem.size(); a++) u16(drawn.mem[a]);
    std::printf("%s (seed %u): %zu triangles, %zu vertices, %zu words of frame, %zu texture words, to %s\n", scene.name.c_str(), seed,
                pb.size(), indexed.frame.vertices.size(), indexed.frame.words(), world.mem.size(), path.c_str());
    return out ? 0 : 1;
}

// Frames of a moving scene for the board, to be put into its memory all at
// once. All numbers little-endian:
//   "PVRM", u32 version (5)
//   u32 frames, background, fog colour, texture words
//   64 bytes: the fog table
//   u16 x texture words (the same for every frame)
//   for each frame: u32 quads, triangles set up for shading; the frame (put_frame above)
//   u16 x 640 x 480, twice: the first frame's image and the last's
int export_frames(const Scene& scene, unsigned first, unsigned count, const std::string& path) {
    std::ofstream out(path, std::ios::binary);
    auto u32 = [&](uint32_t v) { out.put(char(v)).put(char(v >> 8)).put(char(v >> 16)).put(char(v >> 24)); };
    auto u16 = [&](uint32_t v) { out.put(char(v)).put(char(v >> 8)); };
    World world0;
    Frame first_image, last_image;
    size_t triangles = 0, words = 0;
    // A frame's image takes most of the time: several are drawn at once, and written in their order.
    struct Drawn {
        Frame image;
        Stats stats;
    };
    struct Waiting {
        std::string body;
        std::future<Drawn> drawn;
    };
    std::deque<Waiting> waiting;
    const size_t at_once = std::clamp(std::thread::hardware_concurrency() / 2, 1u, 16u);
    unsigned written = 0;
    auto write_one = [&] {
        Drawn d = waiting.front().drawn.get();
        if (written == 0) first_image = d.image;
        if (written == count - 1) last_image = d.image;
        u32(uint32_t(d.stats.hsr.quads)), u32(uint32_t(d.stats.shade.hw_fetches));
        out << waiting.front().body;
        waiting.pop_front(), written++;
    };
    for (unsigned n = 0; n < count; n++) {
        World world;
        std::vector<Record> made;
        IndexedScene indexed = indexed_scene(scene, first + n, world, made);
        if (!indexed.before.empty()) {
            std::fprintf(stderr, "frames: frame %u has passes into textures\n", n);
            return 1;
        }
        if (n == 0) {
            world0 = world;
            out << "PVRM";
            u32(5), u32(count), u32(world.background), u32(world.fog_colour), u32(uint32_t(world.mem.size()));
            for (int i = 0; i < 64; i++) out.put(char(world.fog[i]));
            for (uint16_t w : world.mem) u16(w);
        } else if (world.mem != world0.mem || world.fog != world0.fog || world.background != world0.background ||
                   world.fog_colour != world0.fog_colour) {
            std::fprintf(stderr, "frames: frame %u has other textures or fog than the first\n", n);
            return 1;
        }
        std::ostringstream body;
        auto b32 = [&](uint32_t v) { body.put(char(v)).put(char(v >> 8)).put(char(v >> 16)).put(char(v >> 24)); };
        auto b16 = [&](uint32_t v) { body.put(char(v)).put(char(v >> 8)); };
        Lists lists;
        std::vector<Record> pb = put_frame(indexed.frame, lists, b32, b16);
        triangles += pb.size();
        words += indexed.frame.words();
        if (waiting.size() == at_once) write_one();
        waiting.push_back({body.str(), std::async(std::launch::async, [&world0, pb = std::move(pb), lists = std::move(lists)] {
                               Drawn d;
                               d.image = render(pb, world0, &d.stats, &lists);
                               return d;
                           })});
    }
    while (!waiting.empty()) write_one();
    for (uint16_t c : first_image) u16(c);
    for (uint16_t c : last_image) u16(c);
    std::printf("%s: %u frames from %u, %.1f triangles and %.0f words of frame a frame, %zu texture words, to %s\n", scene.name.c_str(),
                count, first, double(triangles) / count, double(words) / count, world0.mem.size(), path.c_str());
    return out ? 0 : 1;
}

// A picture that another program made (FrameFile), as the board would draw it: its batches one after the other into the same
// framebuffer. Each is held to what this side would have made of its triangles: every word means something, each of its tiles'
// lists is the one make_lists() gives, and no other tile has one. A triangle missing from a list would else be a hole in the picture and
// no more. And the batches have to draw every tile once.
int draw_file(const std::string& path, const std::string& image_path) {
    const FrameFile file = read_frame_file(path);
    std::array<int, TILES> drawn{};
    Frame image(SCREEN_W * SCREEN_H);
    Stats sum;
    uint64_t setups = 0, blocks = 0, textured = 0;
    int wrong = 0;
    for (const auto& [run, words] : file.batches) {
        const IndexedFrame frame = IndexedFrame::unpack(words);
        for (const IndexedTriangle& t : frame.triangles) {
            if (t.material >= frame.materials.size()) throw std::invalid_argument("a triangle of a material that is not there");
            for (uint16_t v : t.v)
                if (v >= frame.vertices.size()) throw std::invalid_argument("a triangle of a vertex that is not there");
        }
        if (frame.pack() != words) throw std::invalid_argument("words that mean nothing");       // pack() looks at the limits, too
        std::vector<bool> translucent(frame.triangles.size());
        for (uint16_t e : frame.entries) {
            if (size_t(e & 0xFFF) >= translucent.size()) throw std::invalid_argument("a list entry of a triangle that is not there");
            if (e & ENTRY_TRANSLUCENT) translucent[e & 0xFFF] = true;
        }
        IndexedFrame own = frame;
        make_lists(own, translucent, true);
        for (size_t tile = 0; tile < size_t(TILES); tile++) {
            if (frame.offset[tile] > frame.offset[tile + 1] || frame.offset[tile + 1] > frame.entries.size()) throw std::invalid_argument("the lists' offsets");
            drawn[tile] += run.has(int(tile));
            wrong += run.has(int(tile)) ? !std::equal(frame.entries.begin() + frame.offset[tile], frame.entries.begin() + frame.offset[tile + 1],
                                                      own.entries.begin() + own.offset[tile], own.entries.begin() + own.offset[tile + 1])
                                        : frame.offset[tile] != frame.offset[tile + 1];
        }
        Stats s;
        Lists lists;
        const std::vector<Record> pb = board_records(frame, &lists);
        render_run(pb, file.world, run, image, &s, lists);
        sum.hsr.quads += s.hsr.quads, sum.pixels_background += s.pixels_background;
        setups += s.shade.hw_fetches, blocks += s.shade.caches.front().fetched, textured += s.shade.textured_pixels;     // (the board's cache is kept from batch to batch)
    }
    if (std::any_of(drawn.begin(), drawn.end(), [](int times) { return times != 1; })) throw std::invalid_argument("the batches do not draw every tile once");
    if (!image_path.empty()) write_ppm(image_path, image);
    std::printf("lists_wrong %d\nquads %llu\nsetups %llu\nblocks %llu\ntextured %llu\nbackground %llu\n", wrong, (unsigned long long)sum.hsr.quads,
                (unsigned long long)setups, (unsigned long long)blocks, (unsigned long long)textured, (unsigned long long)sum.pixels_background);
    return wrong ? 1 : 0;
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
    if (cmd == "draw" && (argc == 3 || (argc == 5 && std::string(argv[3]) == "-o"))) {
        try {
            return draw_file(argv[2], argc == 5 ? argv[4] : "");
        } catch (const std::exception& e) {
            std::fprintf(stderr, "draw: %s: %s\n", argv[2], e.what());
            return 2;
        }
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
    if ((cmd == "run" || cmd == "indexed") && argc > 2) {
        unsigned seed = 1;
        std::string out;
        for (int i = 3; i + 1 < argc; i += 2) {
            std::string opt = argv[i];
            if (opt == "-s") seed = unsigned(std::strtoul(argv[i + 1], nullptr, 0));
            if (opt == "-o") out = argv[i + 1];
        }
        int failed = 0;
        for (const auto& s : scenes())
            if (s.name == argv[2] || (std::string(argv[2]) == "all" && !s.demo_only)) failed |= cmd == "run" ? run(s, seed, out) : run_indexed(s, seed, out);
        if (std::string(argv[2]) != "all" && !find_scene(argv[2])) {
            std::fprintf(stderr, "no scene '%s' (pvr_ref list)\n", argv[2]);
            return 2;
        }
        return failed;
    }
    std::fprintf(stderr, "usage: pvr_ref list | run SCENE|all [-s SEED] [-o FILE.ppm] | indexed SCENE|all [-s SEED] [-o FILE.ppm] | export SCENE [-s SEED] -o FILE | frames SCENE FIRST COUNT -o FILE | draw FILE [-o FILE.ppm] | test\n");
    return 2;
}
