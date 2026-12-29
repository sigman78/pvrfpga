// A showcase drawn live through the graphics API (gpu.hpp): each frame is made when it is wanted, and goes to standard output, from where
// `sw/host/hostlink.py live` takes it to the board. The pipe holds the program back when the board is behind.
//
//   pvr_live stream FIRST COUNT     frames FIRST, FIRST + 1 ..., of the 600 that begin again; COUNT 0: without end
//   pvr_live image SEED ...         these frames, each with the image that is right, for a comparison
//   pvr_live time                   what a frame costs on this PC
//
// The stream, all numbers little-endian:
//   "PVRL", u32 version (1), u32 background, fog colour, texture words, 64 bytes: the fog table, u16 x texture words
//   for each frame: u32 its seed, triangles, words; u16 x words (IndexedFrame::pack)
//       with `image`: then u16 x 640 x 480
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <string>
#include <vector>

#include "gpu.hpp"
#include "lagoon.hpp"
#include "pipeline.hpp"

using namespace pvr;

namespace {

// False: nobody reads any more.
bool put(const std::vector<uint8_t>& bytes) { return std::fwrite(bytes.data(), 1, bytes.size(), stdout) == bytes.size() && std::fflush(stdout) == 0; }
void u16(std::vector<uint8_t>& to, uint32_t v) { to.push_back(uint8_t(v)), to.push_back(uint8_t(v >> 8)); }
void u32(std::vector<uint8_t>& to, uint32_t v) { u16(to, v), u16(to, v >> 16); }

std::vector<uint8_t> head(const World& world) {
    std::vector<uint8_t> out{'P', 'V', 'R', 'L'};
    u32(out, 1), u32(out, world.background), u32(out, world.fog_colour), u32(out, uint32_t(world.mem.size()));
    out.insert(out.end(), world.fog.begin(), world.fog.end());
    for (uint16_t w : world.mem) u16(out, w);
    return out;
}
std::vector<uint8_t> body(unsigned seed, const IndexedFrame& frame) {
    std::vector<uint8_t> out;
    const std::vector<uint16_t> words = frame.pack();
    u32(out, seed), u32(out, uint32_t(frame.triangles.size())), u32(out, uint32_t(words.size()));
    for (uint16_t w : words) u16(out, w);
    return out;
}

int run(int argc, char** argv) {
    const std::string cmd = argc > 1 ? argv[1] : "";
    auto number = [&](int i) { return unsigned(std::strtoul(argv[i], nullptr, 0)); };
    gpu::Device gpu;
    LagoonShow show(gpu);
    if (cmd == "stream" && argc == 4) {
        if (!put(head(gpu.resources()))) return 0;
        const unsigned first = number(2), count = number(3), kind = first / 1000 * 1000;
        for (unsigned n = 0; count == 0 || n < count; n++) {
            const unsigned seed = kind + (first % 1000 + n) % LagoonShow::FRAMES;
            if (!put(body(seed, show.frame(seed)))) return 0;
        }
        return 0;
    }
    if (cmd == "image" && argc > 2) {
        if (!put(head(gpu.resources()))) return 1;
        for (int i = 2; i < argc; i++) {
            const IndexedFrame frame = show.frame(number(i));
            std::vector<uint8_t> out = body(number(i), frame);
            Lists lists;
            const std::vector<Record> records = board_records(frame, &lists);
            for (uint16_t c : render(records, gpu.resources(), nullptr, &lists)) u16(out, c);
            if (!put(out)) return 1;
        }
        return 0;
    }
    if (cmd == "time" && argc == 2) {
        std::vector<double> ms;
        size_t words = 0, most = 0, draws = 0, vertices = 0, polygons = 0, triangles = 0;
        for (unsigned seed = 0; seed < LagoonShow::FRAMES; seed++) {
            const auto from = std::chrono::steady_clock::now();
            const size_t bytes = body(seed, show.frame(seed)).size();
            ms.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count());
            words += bytes / 2, most = std::max(most, bytes / 2);
            const gpu::FrameStats& s = gpu.stats();
            draws += s.draws, vertices += s.vertices, polygons += s.polygons, triangles += s.triangles;
        }
        double sum = 0;
        for (double m : ms) sum += m;
        std::sort(ms.begin(), ms.end());
        const double n = double(ms.size());
        std::printf("a frame on this PC: %.2f ms on average, 99%% %.2f, longest %.2f\n", sum / n, ms[ms.size() * 99 / 100], ms.back());
        std::printf("given: %.0f draws, %.0f vertices, %.0f polygons; to the board: %.0f triangles, %.1f KB (%.1f at most)\n", double(draws) / n, double(vertices) / n,
                    double(polygons) / n, double(triangles) / n, 2 * double(words) / n / 1000, 2 * double(most) / 1000);
        return 0;
    }
    std::fprintf(stderr, "usage: pvr_live stream FIRST COUNT | image SEED ... | time\n");
    return 2;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "pvr_live: %s\n", e.what());
        return 1;
    }
}
