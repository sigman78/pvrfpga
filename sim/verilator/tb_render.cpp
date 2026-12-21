// The tile renderer's hardware against the reference model, frame for frame.
//
//   tb_render [SCENE[:SEED] ...] [-o DIR] [-load 0|1|2]
//
// For each scene (default: a set that the Makefile names) the model
// (sim/ref_model/, linked in) makes the triangles' records, the textures and
// the image that is right. The records and textures are put into the
// simulated SDRAM from outside, the hardware (sim/verilator/tb_render.sv:
// tile_render with arbiter, controller and the strict SDRAM model) draws the
// frame, and its framebuffer is read back and compared, every pixel. With
// -o the hardware's image is written as DIR/SCENE.ppm.
//
// Printed for each scene: the hardware's own counters, of which the clocks
// say what a frame costs on the board's memory: without the display's reads,
// or with -load 1 with reads like them (2: with three quarters of the
// memory's time taken by another reader). See tb_render.sv.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "Vtb_render.h"
#include "Vtb_render___024root.h"
#include "verilated.h"

#include "pipeline.hpp"
#include "scenes.hpp"

using namespace pvr;

namespace {

const uint32_t FB_BASE = 0x080000, LIST_BASE = 0x100000, GEOM_BASE = 0x200000, SHADE_BASE = 0x300000;
const uint32_t STRIDE = 1024;

struct Bench {
    std::unique_ptr<VerilatedContext> ctx = std::make_unique<VerilatedContext>();
    std::unique_ptr<Vtb_render> dut;
    uint64_t clock = 0;

    Bench(int argc, char** argv) {
        ctx->commandArgs(argc, argv);
        dut = std::make_unique<Vtb_render>(ctx.get());
        dut->clk = 0;
        dut->rst = 1;
        dut->load = 0;
        dut->bus_valid = 0;
        for (int i = 0; i < 4; i++) tick();
        dut->rst = 0;
        while (!dut->init_done) tick();
    }

    // One clock: the edge, then inputs may change.
    void tick() {
        dut->clk = 1;
        dut->eval();
        ctx->timeInc(5000);
        dut->clk = 0;
        dut->eval();
        ctx->timeInc(5000);
        clock++;
    }

    auto& mem() { return dut->rootp->tb_render__DOT__u_sdram__DOT__mem; }

    void write(uint8_t addr, uint32_t value) {
        dut->bus_valid = 1;
        dut->bus_write = 1;
        dut->bus_addr = addr;
        dut->bus_wdata = value;
        tick();
        dut->bus_valid = 0;
    }

    uint32_t read(uint8_t addr) {
        dut->bus_valid = 1;
        dut->bus_write = 0;
        dut->bus_addr = addr;
        dut->eval();
        uint32_t value = dut->bus_rdata;
        tick();
        dut->bus_valid = 0;
        return value;
    }
};

bool run(Bench& b, const std::string& name, unsigned seed, const std::string& out_dir) {
    const Scene* scene = find_scene(name);
    if (!scene) {
        std::printf("no scene %s\n", name.c_str());
        return false;
    }
    World world;
    std::vector<Record> pb = scene->make(seed, world);
    Stats stats;
    Frame want = render(pb, world, &stats);

    // The memory, from outside.
    if (world.mem.size() > FB_BASE) {
        std::printf("%s: the textures do not fit below the framebuffer\n", name.c_str());
        return false;
    }
    auto& mem = b.mem();
    for (size_t a = 0; a < world.mem.size(); a++) mem[a] = world.mem[a];
    auto records = [&](const std::vector<Record>& list) {
        for (size_t n = 0; n < list.size(); n++) {
            for (int i = 0; i < 16; i++) {
                mem[GEOM_BASE + 32 * n + 2 * i] = uint16_t(list[n].geom[i]);
                mem[GEOM_BASE + 32 * n + 2 * i + 1] = uint16_t(list[n].geom[i] >> 16);
            }
            for (int i = 0; i < 32; i++) {
                mem[SHADE_BASE + 64 * n + 2 * i] = uint16_t(list[n].shade[i]);
                mem[SHADE_BASE + 64 * n + 2 * i + 1] = uint16_t(list[n].shade[i] >> 16);
            }
        }
        b.write(0x04, uint32_t(list.size()));
    };
    b.write(0x08, GEOM_BASE);
    b.write(0x0C, SHADE_BASE);
    b.write(0x10, LIST_BASE);
    b.write(0x18, world.background);
    b.write(0x1C, world.fog_colour);
    for (unsigned i = 0; i < 64; i++) b.write(0x20, i << 8 | world.fog[i]);

    // The render-to-texture passes before the frame: each a frame of its own
    // for the hardware, and the texture in the memory must then be the model's.
    World drawn = world;
    bool passes_ok = true;
    uint64_t pass_clocks = 0;
    for (size_t k = 0; k < world.before.size(); k++) {
        const Pass& pass = world.before[k];
        Stats ps;
        draw_into(pass.records, drawn, pass.target, &ps);
        records(pass.records);
        b.write(0x14, pass.target.base);
        b.write(0x44, 0x100 | uint32_t(pass.target.nv) << 4 | uint32_t(pass.target.nu));
        uint32_t q0 = b.read(0x34), r0 = b.read(0x38);
        b.write(0x00, 3);
        uint64_t limit = b.clock + 2'000'000;
        b.tick();
        while (b.dut->busy && b.clock < limit) b.tick();
        if (b.dut->busy) {
            std::printf("%s: pass %zu did not finish\n", name.c_str(), k);
            return false;
        }
        pass_clocks += b.read(0x24);
        for (int i = 0; i < 100; i++) b.tick();   // the last words are on their way through the controller
        long wrong = 0;
        size_t words = size_t(1) << (pass.target.nu + pass.target.nv);
        for (size_t a = 0; a < words; a++) {
            if (mem[pass.target.base + a] == drawn.mem[pass.target.base + a]) continue;
            if (wrong++ < 4) std::printf("    word %zu: %04x, the model %04x\n", a, unsigned(mem[pass.target.base + a]), unsigned(drawn.mem[pass.target.base + a]));
        }
        uint32_t q = b.read(0x34) - q0, r = b.read(0x38) - r0;
        if (wrong || q != ps.hsr.quads || r != ps.shade.hw_fetches || b.read(0x30)) {
            std::printf("%s: pass %zu into the texture at %06x, %d x %d: %ld of %zu words differ; quads %u (the model %llu), "
                        "shading records %u (the model %llu)\n", name.c_str(), k, pass.target.base, 1 << pass.target.nu,
                        1 << pass.target.nv, wrong, words, q, (unsigned long long)ps.hsr.quads, r, (unsigned long long)ps.shade.hw_fetches);
            passes_ok = false;
        }
    }
    // (Nothing else of the memory may have changed: the textures are compared whole.)
    for (size_t a = 0; a < world.mem.size(); a++) passes_ok &= mem[a] == drawn.mem[a];
    b.write(0x44, 0);
    records(pb);
    for (int y = 0; y < SCREEN_H; y++)
        for (int x = 0; x < SCREEN_W; x++) mem[FB_BASE + STRIDE * y + x] = 0xDEAD;   // no colour of any scene's

    b.write(0x14, FB_BASE);
    uint32_t quads0 = b.read(0x34), records0 = b.read(0x38);
    b.write(0x00, 3);   // draw, and forget the textures of the scene before
    uint64_t limit = b.clock + 8'000'000;
    b.tick();
    while (b.dut->busy && b.clock < limit) b.tick();
    if (b.dut->busy) {
        std::printf("%s: the frame did not finish\n", name.c_str());
        auto* r = b.dut->rootp;
        #define RN(x) unsigned(r->tb_render__DOT__u_render__DOT__##x)
        std::printf("  state %u tile %u; written %u; feeder: a %u t %u r %u m %u s %u px %u ready %u fetch %u miss %u; pipe on the way %u; "
                    "cache busy %u, asks %u; hsr busy %u\n", RN(state), RN(tile), RN(written), RN(u_shade__DOT__a_valid),
                    RN(u_shade__DOT__t_valid), RN(u_shade__DOT__r_valid), RN(u_shade__DOT__m_valid), RN(u_shade__DOT__s_valid),
                    RN(px_valid), RN(px_ready), RN(u_shade__DOT__fstate), RN(u_shade__DOT__miss), RN(u_pipe__DOT__on_the_way),
                    RN(cache_busy), RN(tex_req_valid), RN(hsr_busy));
        return false;
    }
    for (int i = 0; i < 100; i++) b.tick();

    long differ = 0;
    int first_x = -1, first_y = -1;
    Frame got(SCREEN_W * SCREEN_H);
    for (int y = 0; y < SCREEN_H; y++) {
        for (int x = 0; x < SCREEN_W; x++) {
            uint16_t c = mem[FB_BASE + STRIDE * y + x];
            got[size_t(y * SCREEN_W + x)] = c;
            if (c != want[size_t(y * SCREEN_W + x)]) {
                if (!differ) first_x = x, first_y = y;
                differ++;
            }
        }
    }
    if (!out_dir.empty()) {
        std::ofstream out(out_dir + "/" + name + ".ppm", std::ios::binary);
        out << "P6\n" << SCREEN_W << " " << SCREEN_H << "\n255\n";
        for (uint16_t c : got) {
            Rgb p = expand565(c);
            out.put(char(p.r)).put(char(p.g)).put(char(p.b));
        }
    }

    uint32_t clocks = b.read(0x24), bin = b.read(0x28), worst = b.read(0x2C), dropped = b.read(0x30);
    uint32_t quads = b.read(0x34) - quads0, fetched = b.read(0x38) - records0, blocks = b.read(0x3C);   // counted from the forgetting
    uint32_t over = b.read(0x40);
    std::printf("%s (seed %u): %zu triangles; %s", name.c_str(), seed, pb.size(), differ ? "DIFFERS" : "the model's image");
    if (differ) std::printf(": %ld pixels, the first at %d,%d (%04x, the model %04x)", differ, first_x, first_y,
                            got[size_t(first_y * SCREEN_W + first_x)], want[size_t(first_y * SCREEN_W + first_x)]);
    if (differ) {
        // What the model has at that pixel: every triangle that covers it.
        int x = first_x, y = first_y;
        for (size_t n = 0; n < pb.size(); n++) {
            const Record& r = pb[n];
            if (x < r.xmin() || x > r.xmax() || y < r.ymin() || y > r.ymax()) continue;
            bool inside = true;
            for (int i = 0; i < 3; i++) inside &= r.e0(i) + 16 * r.a(i) * x + 16 * r.b(i) * y >= 0;
            if (!inside) continue;
            uint32_t value[Record::PLANES];
            for (int i = 0; i < Record::PLANES; i++) value[i] = r.shade[3 * i] + r.shade[3 * i + 1] * uint32_t(x) + r.shade[3 * i + 2] * uint32_t(y);
            int d = int((r.z0() + r.dzdx() * uint32_t(x) + r.dzdy() * uint32_t(y)) >> 16);
            std::printf("\n    triangle %zu covers it: depth %d, colour %04x", n, d, shade_pixel(r, value, d, x, y, world));
        }
    }
    std::printf("\n  clocks %u (%.1f frames a second at 83.3 MHz, %.1f at 100): Pass 1 %u, a tile %.0f on average, %u the longest, %u of 300 over 5,600\n",
                clocks, 5e8 / 6 / clocks, 1e8 / clocks, bin, (clocks - bin) / 300.0, worst, over);
    std::printf("  quads %u (the model %llu), shading records fetched %u (the model %llu), texture blocks %u, list entries dropped %u\n", quads,
                (unsigned long long)stats.hsr.quads, fetched, (unsigned long long)stats.shade.hw_fetches, blocks, dropped);
    std::fflush(stdout);
    if (!world.before.empty())
        std::printf("  before it %zu passes into textures: %llu clocks; %s\n", world.before.size(), (unsigned long long)pass_clocks,
                    passes_ok ? "the textures are the model's" : "NOT the model's");
    bool ok = !differ && passes_ok && quads == stats.hsr.quads && fetched == stats.shade.hw_fetches && dropped == 0;
    if (b.dut->model_errors) {
        std::printf("  the SDRAM model counted %u broken rules\n", b.dut->model_errors);
        ok = false;
    }
    return ok;
}

}  // namespace

int main(int argc, char** argv) {
    std::vector<std::pair<std::string, unsigned>> todo;
    std::string out_dir;
    int load = 0;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "-load" && i + 1 < argc) {
            load = std::atoi(argv[++i]);
        } else if (a == "-o" && i + 1 < argc) {
            out_dir = argv[++i];
        } else if (a[0] != '+') {
            size_t colon = a.find(':');
            todo.push_back({a.substr(0, colon), colon == std::string::npos ? 1u : unsigned(std::stoul(a.substr(colon + 1)))});
        }
    }
    if (todo.empty()) todo = {{"town", 1}};
    Bench b(argc, argv);
    b.dut->load = uint8_t(load);
    if (load) std::printf("another reader on the memory: load %d\n", load);
    bool ok = true;
    for (auto& [name, seed] : todo) ok &= run(b, name, seed, out_dir);
    b.dut->final();
    std::printf("tb_render: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
