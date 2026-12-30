// The tile renderer's hardware against the reference model, frame for frame.
//
//   tb_render [SCENE[:SEED] | FILE.pvrf ...] [-o DIR] [-load 0|1|2] [-upload WORDS] [-batches VERTICES] [-columns]
//
// For each scene (default: a set that the Makefile names) the model
// (sim/ref_model/, linked in) makes the frame of vertices, triangles and tile
// lists (indexed.hpp), the textures and the image that is right. A scene with more vertices than the
// format has is cut to its first triangles that fit. Frame and
// textures are put into the simulated SDRAM from outside, the hardware (sim/verilator/tb_render.sv:
// tile_render with arbiter, controller and the strict SDRAM model) draws the
// frame, and its framebuffer is read back and compared, every pixel. With
// -o the hardware's image is written as DIR/SCENE.ppm.
//
// Printed for each scene: the hardware's own counters, of which the clocks
// say what a frame costs on the board's memory: without the display's reads,
// or with -load 1 with reads like them (2: with three quarters of the
// memory's time taken by another reader). -upload has the PC write so many words over the FT232H while the frame
// is drawn, as `hostlink.py live` does. See tb_render.sv.
//
// With -batches each frame is cut into batches of tiles (indexed.hpp, cut()) with so many vertices at most, and they are drawn one
// after the other into the framebuffer, by rows, or with -columns by columns; the picture has to be that of the frame in one piece. Each
// batch is put into the memory while the one before is drawn. A FILE.pvrf (FrameFile) has its batches from the program that made it; there
// the picture has to be the model's of the same batches.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "Vtb_render.h"
#include "Vtb_render___024root.h"
#include "verilated.h"

#include "indexed.hpp"
#include "pipeline.hpp"
#include "scenes.hpp"
#include "setup.hpp"

using namespace pvr;

namespace {

const uint32_t FB_BASE = 0x080000, FRAME_BASE[2] = {0x200000, 0x220000}, FRAMES_END = 0x240000;
const uint32_t STRIDE = 1024;

struct Bench {
    std::unique_ptr<VerilatedContext> ctx = std::make_unique<VerilatedContext>();
    std::unique_ptr<Vtb_render> dut;
    uint64_t clock = 0;
    uint64_t up_done = 0;       // when the last word of an upload was written

    Bench(int argc, char** argv) {
        ctx->commandArgs(argc, argv);
        dut = std::make_unique<Vtb_render>(ctx.get());
        dut->clk = 0;
        dut->rst = 1;
        dut->load = 0;
        dut->up_start = 0, dut->up_words = 0;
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
        if (!up_done && !dut->up_left) up_done = clock;
    }

    auto& mem() { return dut->rootp->tb_render__DOT__u_sdram__DOT__mem; }

    // Clocks until the frame is done or `limit` is reached. Every triangle that Pass 2A or Pass 2B sets up on
    // the way is held to `records`, word for word: an image can be right by a step that is wrong in its last bit.
    long setups = 0, wrong_setups = 0, shade_setups = 0, wrong_shade_setups = 0;
    // Where the clocks go: in Pass 2A, in Pass 2B, and of those with a pixel waiting for its triangle's set-up.
    // (The numbers are tile_render's states A_HSR, A_WAIT, A_READY; B_WAIT, B_TAKE.)
    long fragments = 0, not_drawn = 0;     // translucent pixels shaded; of those, that the end does not draw
    // What the look before shading does with each translucent pixel, in their order, by tile: left out, or not.
    std::array<std::vector<bool>, TILES> left_out;
    // The register SKIPPED, without a clock for it: a read more would move all frames after it against the refresh, and
    // the old scenes' clocks are compared from one version to the next. The register itself is read once, at the end.
    uint32_t skipped() { return dut->rootp->tb_render__DOT__u_render__DOT__skipped; }
    template <class R> void see_look(R* r) {
        if (!(r->tb_render__DOT__u_render__DOT__u_quads__DOT__v >> 3 & 1)) return;      // stage 4 of [4:1]
        unsigned mask = r->tb_render__DOT__u_render__DOT__u_quads__DOT__stay, out = r->tb_render__DOT__u_render__DOT__u_quads__DOT__leave_out;
        auto& tile = left_out[size_t(r->tb_render__DOT__u_render__DOT__b_ty * TILES_X + r->tb_render__DOT__u_render__DOT__b_tx)];
        for (int k = 0; k < 4; k++)
            if ((mask | out) >> k & 1) tile.push_back(out >> k & 1);
    }
    // The texture cache: every lookup that finds all it needs is done by the model's cache too (TexCache, two ways of 256 sets), and by then both
    // must have fetched as many blocks. An image does not show a block that is pushed out too soon.
    // That follows what the RTL asks for. That it asks for the blocks its pixels need and for no others is `asked`, against the model's frame.
    TexCache cache{64, 256, 2};
    long lookups = 0, wrong_fetches = 0;
    template <class R> void see_cache(R* r) {
        if (r->tb_render__DOT__u_render__DOT__u_cache__DOT__state == 0) cache.clear();      // C_FORGET
        if (!r->tb_render__DOT__u_render__DOT__u_cache__DOT__v3 || r->tb_render__DOT__u_render__DOT__u_cache__DOT__ok3 != 255) return;
        lookups++;
        uint32_t addr[8];
        int count = 0;
        for (unsigned quarter = 0; quarter < 8; quarter++) {        // four of the pixel's level, four of the next
            if (!(r->tb_render__DOT__u_render__DOT__u_cache__DOT__need3 >> quarter & 1)) continue;
            uint32_t block = 0;
            for (unsigned i = 0; i < 18; i++)
                block |= (r->tb_render__DOT__u_render__DOT__u_cache__DOT__block3[(18 * quarter + i) / 32] >> (18 * quarter + i) % 32 & 1) << i;
            addr[count++] = block << 6 | (quarter & 3);
        }
        cache.use(addr, count);
        if (cache.fetched != r->tb_render__DOT__u_render__DOT__u_cache__DOT__fetches && wrong_fetches++ < 3)
            std::printf("    texture lookup %ld: %u blocks fetched, the model %llu\n", lookups, unsigned(r->tb_render__DOT__u_render__DOT__u_cache__DOT__fetches),
                        (unsigned long long)cache.fetched);
    }
    long hsr_clocks = 0, shade_clocks = 0, waiting_clocks = 0, a_idle_clocks = 0, b_idle_clocks = 0;
    template <class R> static bool dut_fr(R* r) { return r->tb_render__DOT__u_render__DOT__fr_valid && r->tb_render__DOT__u_render__DOT__fr_ready; }
    template <class R> static bool dut_not_drawn(R* r) {
        return r->tb_render__DOT__u_render__DOT__u_blend__DOT__v[4] && !r->tb_render__DOT__u_render__DOT__u_blend__DOT__drawn_5;
    }
    void draw(uint64_t limit, const std::vector<Record>& records) {
        auto* r = dut->rootp;
        for (auto& t : left_out) t.clear();
        tick();
        while (dut->busy && clock < limit) {
            if (r->tb_render__DOT__u_render__DOT__u_hsr__DOT__su_done && r->tb_render__DOT__u_render__DOT__u_hsr__DOT__su_drawn) {
                size_t n = r->tb_render__DOT__u_render__DOT__u_hsr__DOT__in_tag;
                const auto& got = r->tb_render__DOT__u_render__DOT__u_hsr__DOT__su_record;
                bool same = n < records.size();
                for (int i = 0; same && i < HSR_FIELDS; i++) same = got[i] == records[n].geom[size_t(i)];
                setups++;
                if (!same && wrong_setups++ < 3) {
                    std::printf("    triangle %zu set up differently:", n);
                    for (int i = 0; i < HSR_FIELDS; i++) std::printf(" %08x", unsigned(got[i]));
                    std::printf("\n    the model:                  ");
                    for (int i = 0; n < records.size() && i < HSR_FIELDS; i++) std::printf(" %08x", records[n].geom[size_t(i)]);
                    std::printf("\n");
                }
            }
            unsigned a_state = r->tb_render__DOT__u_render__DOT__a_state, b_state = r->tb_render__DOT__u_render__DOT__b_state;
            hsr_clocks += a_state == 5 || a_state == 6;
            shade_clocks += b_state == 2;
            a_idle_clocks += a_state == 7;
            b_idle_clocks += b_state == 1;
            fragments += dut_fr(r);
            not_drawn += dut_not_drawn(r);
            see_look(r);
            see_cache(r);
            waiting_clocks += r->tb_render__DOT__u_render__DOT__u_shade__DOT__w_valid && !r->tb_render__DOT__u_render__DOT__u_shade__DOT__w_ok;
            if (r->tb_render__DOT__u_render__DOT__u_shade__DOT__su_done) {
                size_t n = r->tb_render__DOT__u_render__DOT__u_shade__DOT__su_triangle;
                const auto& got = r->tb_render__DOT__u_render__DOT__u_shade__DOT__su_record;
                bool same = n < records.size();
                for (int i = 0; same && i < SHADE_FIELDS; i++) same = got[i] == records[n].shade[size_t(i)];
                shade_setups++;
                if (!same) wrong_setups++;
                if (!same && wrong_shade_setups++ < 3) {
                    std::printf("    triangle %zu set up for shading differently:", n);
                    for (int i = 0; i < SHADE_FIELDS; i++) std::printf(" %08x", unsigned(got[i]));
                    std::printf("\n    the model:                              ");
                    for (int i = 0; n < records.size() && i < SHADE_FIELDS; i++) std::printf(" %08x", records[n].shade[size_t(i)]);
                    std::printf("\n");
                }
            }
            tick();
        }
    }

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

struct Cutting {
    int vertices = 0;         // at most so many in a batch; 0: the frame in one piece
    bool columns = false;
};

// TILES for a run.
uint32_t tiles_register(const TileRun& run) {
    auto place = [](int tile) { return uint32_t(tile / TILES_X) << 8 | uint32_t(tile % TILES_X); };
    return uint32_t(run.columns) << 31 | place(run.last) << 16 | place(run.first);
}

bool run(Bench& b, const std::string& name, unsigned seed, const std::string& out_dir, const Cutting& cutting) {
    // "odd" is the mesh with what no scene has: two of every five triangles culled by a material of their own
    // (one by each sign of the area), every seventh list entry translucent (moved behind its tile's opaque ones,
    // as the format wants it), and at the end of the last tile's list five entries to be passed over: three that
    // name no triangle, one of them translucent, and then an opaque triangle behind a translucent one. And its materials
    // have no texture, but every switch for one: MIP levels, two of them, a size.
    bool odd = name == "odd";
    World world;
    IndexedScene indexed;
    size_t made_triangles = 0, textures_from = 0;
    std::vector<Batch> batches;                       // what is drawn, one after the other
    if (name.ends_with(".pvrf")) {
        FrameFile file = read_frame_file(name);
        world = std::move(file.world), textures_from = file.texture_base;
        for (const auto& [run, words] : file.batches) batches.push_back({run, IndexedFrame::unpack(words)});
        if (textures_from < FRAMES_END) {
            std::printf("%s: textures where the frames go\n", name.c_str());
            return false;
        }
    } else {
        const Scene* scene = find_scene(odd ? "mesh" : name);
        if (!scene) {
            std::printf("no scene %s\n", name.c_str());
            return false;
        }
        SourceLog log;
        log_sources(&log);
        std::vector<Record> made = scene->make(seed, world);
        log_sources(nullptr);
        made_triangles = made.size();
        indexed = build_indexed_scene(made, world, log);
        if (world.mem.size() > FB_BASE) {
            std::printf("%s: the textures do not fit below the framebuffer\n", name.c_str());
            return false;
        }
    }
    uint32_t passed_over = 0;
    if (odd) {
        IndexedFrame& f = indexed.frame;
        for (IndexedMaterial& each : f.materials) each.mip = each.trilinear = each.tex_levels = true, each.tex_nu = each.tex_nv = 6;
        IndexedMaterial m = f.materials[0];
        m.cull = CULL_NEGATIVE, f.materials.push_back(m);
        m.cull = CULL_POSITIVE, f.materials.push_back(m);
        for (size_t n = 0; n < f.triangles.size(); n++)
            if (n % 5 == 1 || n % 5 == 2) f.triangles[n].material = uint8_t(n % 5);
        for (size_t i = 0; i < f.entries.size(); i += 7) f.entries[i] |= ENTRY_TRANSLUCENT;
        for (size_t tile = 0; tile < TILES; tile++)
            std::stable_partition(f.entries.begin() + f.offset[tile], f.entries.begin() + f.offset[tile + 1],
                                  [](uint16_t e) { return !(e & ENTRY_TRANSLUCENT); });
        const uint16_t none = uint16_t(f.triangles.size()), over = ENTRY_TRANSLUCENT;
        for (uint16_t e : {uint16_t(over | (none - 1)), none, uint16_t(0xFFF), uint16_t(over | (none + 1)), uint16_t(1), uint16_t(2)}) {
            f.entries.push_back(e);
            f.offset[TILES]++;
            passed_over += e != (over | (none - 1));
        }
    }

    // "overlays" has blend functions on its opaque materials too, which must mean nothing there, not for the fog either.
    if (name == "overlays") {
        IndexedFrame& f = indexed.frame;
        std::vector<bool> over_it(f.materials.size());
        for (uint16_t e : f.entries)
            if (e & ENTRY_TRANSLUCENT) over_it[f.triangles[e & 0xFFF].material] = true;
        for (size_t i = 0; i < f.materials.size(); i++)
            if (!over_it[i]) f.materials[i].blend = 1 + int(i % 5);
    }

    // "leaves" has a reference on its opaque materials too, which must mean nothing there. (No scene can ask for that.)
    if (name == "leaves") {
        IndexedFrame& f = indexed.frame;
        std::vector<bool> over_it(f.materials.size());
        for (uint16_t e : f.entries)
            if (e & ENTRY_TRANSLUCENT) over_it[f.triangles[e & 0xFFF].material] = true;
        for (size_t i = 0; i < f.materials.size(); i++)
            if (!over_it[i] && f.materials[i].depth_func != DEPTH_ALWAYS) f.materials[i].alpha_ref = 255, f.materials[i].alpha = 0;
    }

    // The batches; the frame in one piece is one of all tiles, and is drawn without a word of TILES.
    const bool whole = batches.empty() && !cutting.vertices;
    if (batches.empty() && cutting.vertices) {
        CutLimits limits;
        limits.vertices = cutting.vertices;
        try {
            batches = cut(indexed.frame, cutting.columns, limits);
        } catch (const std::exception& e) {
            std::printf("%s: %s\n", name.c_str(), e.what());
            return false;
        }
    }
    if (whole) batches.push_back({{}, indexed.frame});

    // The memory, from outside.
    auto& mem = b.mem();
    for (size_t a = textures_from; a < world.mem.size(); a++) mem[a] = world.mem[a];
    // A frame's words into the memory; the records as the board is to set them up, and the lists as the passes
    // take them, are handed back for the model.
    auto load = [&](const IndexedFrame& frame, Lists& lists, uint32_t base = FRAME_BASE[0]) {
        std::vector<uint16_t> words = frame.pack();
        for (size_t a = 0; a < words.size(); a++) mem[base + a] = words[a];
        return board_records(frame, &lists);
    };
    if (b.read(0x48) != (0x50560000u | uint32_t(FRAME_FORMAT))) {
        std::printf("%s: the register ID is %08x\n", name.c_str(), b.read(0x48));
        return false;
    }
    b.write(0x08, FRAME_BASE[0]);
    b.write(0x18, world.background);
    b.write(0x1C, world.fog_colour);
    for (unsigned i = 0; i < 64; i++) b.write(0x20, i << 8 | world.fog[i]);

    // The render-to-texture passes before the frame: each a frame of its own
    // for the hardware, and the texture in the memory must then be the model's.
    World drawn = world;
    drawn.before.clear();
    bool passes_ok = true;
    uint64_t pass_clocks = 0;
    for (size_t k = 0; k < world.before.size(); k++) {
        const IndexedPass& pass = indexed.before[k];
        Stats ps;
        Lists pass_lists;
        std::vector<Record> pass_records = load(pass.frame, pass_lists);
        draw_into(pass_records, drawn, pass.target, &ps, &pass_lists);
        b.write(0x14, pass.target.base);
        b.write(0x44, 0x100 | uint32_t(pass.target.nv) << 4 | uint32_t(pass.target.nu));
        uint32_t q0 = b.read(0x34), r0 = b.read(0x38), p0 = b.read(0x30);
        if (!whole) b.write(0x50, tiles_register({21, 22, true}));     // (TILES means nothing for a texture, asked for or not)
        b.write(0x00, whole ? 3 : 7);
        const uint64_t asked0 = b.cache.asked;
        b.draw(b.clock + 2'000'000, pass_records);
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
        if (b.cache.asked - asked0 != ps.shade.caches[0].asked) {
            std::printf("%s: pass %zu asked for other texture blocks than the model\n", name.c_str(), k);
            passes_ok = false;
        }
        if (wrong || q != ps.hsr.quads || r != ps.shade.hw_fetches || b.read(0x30) != p0) {
            std::printf("%s: pass %zu into the texture at %06x, %d x %d: %ld of %zu words differ; quads %u (the model %llu), "
                        "shading records %u (the model %llu)\n", name.c_str(), k, pass.target.base, 1 << pass.target.nu,
                        1 << pass.target.nv, wrong, words, q, (unsigned long long)ps.hsr.quads, r, (unsigned long long)ps.shade.hw_fetches);
            passes_ok = false;
        }
    }
    // (Nothing else of the memory may have changed: the textures are compared whole.)
    for (size_t a = textures_from; a < world.mem.size(); a++) passes_ok &= mem[a] == drawn.mem[a];
    b.write(0x44, 0);
    const size_t count = batches.size();
    std::vector<Lists> lists(count);
    std::vector<std::vector<Record>> records(count);
    std::vector<Stats> stats(count);
    Frame want(SCREEN_W * SCREEN_H);
    auto prepare = [&](size_t k) { records[k] = load(batches[k].frame, lists[k], FRAME_BASE[k % 2]); };
    prepare(0);
    // The picture that is right is that of the frame in one piece, if there is one.
    if (!whole && !indexed.frame.triangles.empty()) {
        Lists all;
        std::vector<Record> pb = board_records(indexed.frame, &all);
        want = render(pb, drawn, nullptr, &all);
    }
    for (int y = 0; y < SCREEN_H; y++)
        for (int x = 0; x < SCREEN_W; x++) mem[FB_BASE + STRIDE * y + x] = 0xDEAD;   // no colour of any scene's

    b.write(0x14, FB_BASE);
    uint32_t quads0 = b.read(0x34), records0 = b.read(0x38), passed0 = b.read(0x30);
    long fragments0 = b.fragments, not_drawn0 = b.not_drawn;
    long setups0 = b.setups, wrong0 = b.wrong_setups, shade0 = b.shade_setups;
    long hsr0 = b.hsr_clocks, shading0 = b.shade_clocks, waiting0 = b.waiting_clocks;
    long a_idle0 = b.a_idle_clocks, b_idle0 = b.b_idle_clocks;
    const long wrong_fetches0 = b.wrong_fetches;
    const uint64_t asked0 = b.cache.asked;
    uint64_t up_from = 0;

    uint32_t clocks = 0, bin = 0, worst = 0, over = 0, skipped = 0;      // over the batches
    uint64_t all = 0, behind = 0;                      // translucent pixels, and those that could be left out
    size_t looked_at = 0;
    long differ = 0;
    std::string each;                                  // each batch's tiles and clocks
    for (size_t k = 0; k < count; k++) {
        const Batch& batch = batches[k];
        // The model's part of the picture: of a cut frame only its counts are wanted, and that it has the same picture is seen on the way.
        Frame part = want;
        render_run(records[k], drawn, batch.run, part, &stats[k], lists[k]);
        if (whole || indexed.frame.triangles.empty()) want = part;
        else if (part != want) std::printf("%s: batch %zu is another picture in the model\n", name.c_str(), k), differ++;

        const uint32_t skipped0 = b.skipped();
        if (!whole) {
            b.write(0x08, FRAME_BASE[k % 2]);
            b.write(0x50, tiles_register(batch.run));
            if (b.read(0x50) != tiles_register(batch.run)) std::printf("%s: TILES reads %08x\n", name.c_str(), b.read(0x50)), differ++;
        }
        b.write(0x00, (k ? 1 : 3) | (whole ? 0 : 4));  // draw, and forget the textures of the scene before
        if (!k) {
            up_from = b.clock;
            if (b.dut->up_words) b.dut->up_start = 1, b.tick(), b.dut->up_start = 0;
            b.up_done = 0;
        }
        if (k + 1 < count) prepare(k + 1);             // (into the other place, while this one is loaded and drawn)
        b.draw(b.clock + 8'000'000, records[k]);
        if (b.dut->busy) {
            std::printf("%s: the frame did not finish\n", name.c_str());
            auto* r = b.dut->rootp;
            #define RN(x) unsigned(r->tb_render__DOT__u_render__DOT__##x)
            std::printf("  batch %zu; state %u tile %u; written %u; feeder: a %u t %u w %u ok %u r %u m %u s %u px %u ready %u fill %u todo %u span %u; pipe on the way %u; "
                        "cache busy %u, asks %u; hsr busy %u\n", k, RN(a_state) * 10 + RN(b_state), RN(tile), RN(written), RN(u_shade__DOT__a_valid),
                        RN(u_shade__DOT__t_valid), RN(u_shade__DOT__w_valid), RN(u_shade__DOT__w_ok), RN(u_shade__DOT__r_valid),
                        RN(u_shade__DOT__m_valid), RN(u_shade__DOT__s_valid), RN(px_valid), RN(px_ready), RN(u_shade__DOT__fill),
                        RN(u_shade__DOT__todo), RN(u_shade__DOT__span), RN(u_blend__DOT__out),
                        RN(cache_busy), RN(tex_req_valid), RN(hsr_busy));
            return false;
        }
        const uint32_t took = b.read(0x24), loading = b.read(0x28);
        clocks += took, bin += loading, worst = std::max(worst, b.read(0x2C)), over += b.read(0x40);
        each += (each.empty() ? "" : ", ") + std::to_string(batch.run.first) + " to " + std::to_string(batch.run.last) + ": " + std::to_string(batch.frame.vertices.size()) +
                " vertices, " + std::to_string(took) + " clocks (" + std::to_string(loading) + ")";
        // Which translucent pixels are left out before shading is a matter of clocks. The model is told which they were and
        // goes through the batch again: then its counts are the RTL's, and it says whether one of them should have been drawn.
        const uint32_t left = b.skipped() - skipped0;
        skipped += left, all += stats[k].shade.fragments, behind += stats[k].shade.fragments_behind;
        for (const auto& t : b.left_out) looked_at += t.size();
        if (left) {
            Stats again;
            again.shade.look = [&](int tile, size_t n) { return n < b.left_out[size_t(tile)].size() && b.left_out[size_t(tile)][n] ? Shade::LOOK_SKIP : Shade::LOOK_NO; };
            Frame same = want;
            render_run(records[k], drawn, batch.run, same, &again, lists[k]);
            differ += same != want;
            stats[k] = again;
        }
    }
    for (int i = 0; i < 100; i++) b.tick();

    int first_x = -1, first_y = -1;
    Frame got(SCREEN_W * SCREEN_H);
    for (int y = 0; y < SCREEN_H; y++) {
        for (int x = 0; x < SCREEN_W; x++) {
            uint16_t c = mem[FB_BASE + STRIDE * y + x];
            got[size_t(y * SCREEN_W + x)] = c;
            if (c != want[size_t(y * SCREEN_W + x)]) {
                if (first_x < 0) first_x = x, first_y = y;
                differ++;
            }
        }
    }
    if (!out_dir.empty()) {
        std::ofstream out(out_dir + "/" + name.substr(name.find_last_of('/') + 1) + ".ppm", std::ios::binary);
        out << "P6\n" << SCREEN_W << " " << SCREEN_H << "\n255\n";
        for (uint16_t c : got) {
            Rgb p = expand565(c);
            out.put(char(p.r)).put(char(p.g)).put(char(p.b));
        }
    }

    uint32_t dropped = b.read(0x30) - passed0;
    uint32_t quads = b.read(0x34) - quads0, fetched = b.read(0x38) - records0, blocks = b.read(0x3C);   // counted from the forgetting
    // The model's counts, over the batches.
    uint64_t want_quads = 0, want_fetches = 0, want_asked = 0, want_fragments = 0, want_skipped = 0, skipped_wrong = 0;
    long clear = 0;
    size_t triangles = 0, vertices = 0, entries = 0, words = 0;
    for (size_t k = 0; k < count; k++) {
        const Shade& sh = stats[k].shade;
        want_quads += stats[k].hsr.quads, want_fetches += sh.hw_fetches, want_asked += sh.caches[0].asked, want_fragments += sh.fragments;
        want_skipped += sh.fragments_skipped, skipped_wrong += sh.skipped_wrong, clear += long(sh.fragments_clear + sh.fragments_hidden);
        triangles += records[k].size(), vertices += batches[k].frame.vertices.size(), entries += batches[k].frame.offset[TILES], words += batches[k].frame.words();
    }
    std::printf("%s (seed %u): %zu triangles", name.c_str(), seed, triangles);
    if (whole && triangles != made_triangles) std::printf(" of %zu (the first that fit)", made_triangles);
    std::printf(", %zu vertices, %zu list entries, %zu words; %s", vertices, entries, words, differ ? "DIFFERS" : "the model's image");
    if (differ && first_x >= 0) {
        std::printf(": %ld pixels, the first at %d,%d (%04x, the model %04x)", differ, first_x, first_y,
                    got[size_t(first_y * SCREEN_W + first_x)], want[size_t(first_y * SCREEN_W + first_x)]);
        // What the model has at that pixel: every triangle that covers it.
        int x = first_x, y = first_y;
        for (size_t k = 0; k < count; k++) {
            if (!batches[k].run.has(y / TILE * TILES_X + x / TILE)) continue;
            for (size_t n = 0; n < records[k].size(); n++) {
                const Record& r = records[k][n];
                if (x < r.xmin() || x > r.xmax() || y < r.ymin() || y > r.ymax()) continue;
                bool inside = true;
                for (int i = 0; i < 3; i++) inside &= r.e0(i) + 16 * r.a(i) * x + 16 * r.b(i) * y >= 0;
                if (!inside) continue;
                uint32_t value[Record::PLANES];
                for (int i = 0; i < Record::PLANES; i++) {
                    const uint32_t* p = &r.shade[size_t(Record::plane_at(i))];
                    value[i] = p[0] + p[1] * uint32_t(x) + p[2] * uint32_t(y);
                }
                int d = int((r.z0() + r.dzdx() * uint32_t(x) + r.dzdy() * uint32_t(y)) >> 16);
                std::printf("\n    batch %zu, triangle %zu covers it: depth %d, colour %04x", k, n, d, shade_pixel(r, value, d, x, y, drawn));
            }
        }
    }
    if (!whole) std::printf("\n  %zu batches by %s: %s", count, batches[0].run.columns ? "columns" : "rows", each.c_str());
    if (b.dut->up_words) {
        const unsigned left = b.dut->up_left;
        if (left) std::printf("\n  uploaded meanwhile: %u of %u words when the frame was done", unsigned(b.dut->up_words) - left, unsigned(b.dut->up_words));
        else std::printf("\n  uploaded meanwhile: %u words in %.2f ms", unsigned(b.dut->up_words), double(b.up_done - up_from) / 83333.3);
        while (b.dut->up_left) b.tick();
    }
    std::printf("\n  clocks %u (%.1f frames a second at 83.3 MHz, %.1f at 100): the load %u, a tile %.0f on average, %u the longest, %u of 300 over 5,600\n",
                clocks, 5e8 / 6 / clocks, 1e8 / clocks, bin, (clocks - bin) / 300.0, worst, over);
    std::printf("  quads %u (the model %llu), shading set-ups %u (the model %llu), texture blocks %u (the model %llu), list entries passed over %u (should be %u)\n", quads,
                (unsigned long long)want_quads, fetched, (unsigned long long)want_fetches, blocks, (unsigned long long)b.cache.fetched, dropped, passed_over);
    if (behind || skipped)
        std::printf("  translucent pixels %llu, left out before shading %u (the model %llu), at most %llu could be; of those left out %llu would have been drawn\n",
                    (unsigned long long)all, skipped, (unsigned long long)want_skipped, (unsigned long long)behind, (unsigned long long)skipped_wrong);
    bool look_ok = looked_at == all && skipped == want_skipped && skipped <= behind && !skipped_wrong;
    // (An image does not show a look that finds nothing. Most of what can be left out has to be: 96% and more when this was written.)
    if (name == "forest" || name == "leaves") look_ok &= skipped * uint64_t(10) >= behind * 9;
    long shaded = b.fragments - fragments0, not_drawn = b.not_drawn - not_drawn0;
    if (want_fragments || shaded)
        std::printf("  translucent pixels shaded %ld (the model %llu), of them not drawn %ld (the model %ld)\n", shaded, (unsigned long long)want_fragments, not_drawn, clear);
    std::printf("  triangles set up %ld for Pass 2A, %ld for Pass 2B; %ld not as the model has them\n", b.setups - setups0,
                b.shade_setups - shade0, b.wrong_setups - wrong0);
    std::printf("  Pass 2A %ld clocks and %ld waiting for Pass 2B to take its tile; Pass 2B %ld, of them %ld with a pixel waiting "
                "for a set-up, and %ld waiting for a tile\n", b.hsr_clocks - hsr0, b.a_idle_clocks - a_idle0,
                b.shade_clocks - shading0, b.waiting_clocks - waiting0, b.b_idle_clocks - b_idle0);
    std::fflush(stdout);
    if (!world.before.empty())
        std::printf("  before it %zu passes into textures: %llu clocks; %s\n", world.before.size(), (unsigned long long)pass_clocks,
                    passes_ok ? "the textures are the model's" : "NOT the model's");
    const bool asked_ok = b.cache.asked - asked0 == want_asked;
    if (!asked_ok) std::printf("  the pixels asked for other texture blocks than the model's\n");
    bool ok = asked_ok && !differ && passes_ok && quads == want_quads && fetched == want_fetches && dropped == passed_over && b.wrong_setups == wrong0 && b.wrong_fetches == wrong_fetches0 && blocks == b.cache.fetched &&
              look_ok && shaded == long(want_fragments) && not_drawn == clear;
    if (b.dut->model_errors) {
        std::printf("  the SDRAM model counted %u broken rules\n", b.dut->model_errors);
        ok = false;
    }
    return ok;
}

// A run of tiles that is none (it ends before it begins, or begins or ends beyond the screen) has to come to an end all the same: a
// renderer that stays busy is there for good. What it draws of the frame that is in the memory is only looked at for the tiles behind the first.
bool runs_that_are_none(Bench& b) {
    bool ok = true;
    for (uint32_t tiles : {0x0000020Cu, 0x8000020Cu, 0x0F1F0F1Fu, 0x8F1F0F1Fu, 0x000A0E13u, 0x8E130F05u, 0x0E13001Fu, 0x8F000E13u}) {
        b.write(0x50, tiles);
        b.write(0x00, 5);
        b.draw(b.clock + 8'000'000, {});
        if (b.dut->busy) {
            std::printf("a run of tiles %08x never ends\n", tiles);
            return false;
        }
        for (int i = 0; i < 100; i++) b.tick();
    }
    // Afterwards a frame without a word of tiles is all of them.
    auto& mem = b.mem();
    for (int tile = 0; tile < TILES; tile++) mem[FB_BASE + STRIDE * uint32_t(tile / TILES_X * TILE) + uint32_t(tile % TILES_X * TILE)] = 0xDEAD;
    b.write(0x18, 0x1234);
    b.write(0x00, 1);
    b.draw(b.clock + 8'000'000, {});
    for (int i = 0; i < 100; i++) b.tick();
    for (int tile = 0; tile < TILES; tile++) ok &= mem[FB_BASE + STRIDE * uint32_t(tile / TILES_X * TILE) + uint32_t(tile % TILES_X * TILE)] != 0xDEAD;
    if (!ok) std::printf("a frame after a run of tiles is not whole\n");
    return ok;
}

}  // namespace

int main(int argc, char** argv) {
    std::vector<std::pair<std::string, unsigned>> todo;
    std::string out_dir;
    int load = 0, upload = 0;
    Cutting cutting;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "-upload" && i + 1 < argc) {
            upload = std::atoi(argv[++i]);
            continue;
        }
        if (a == "-batches" && i + 1 < argc) {
            cutting.vertices = std::atoi(argv[++i]);
        } else if (a == "-columns") {
            cutting.columns = true;
        } else if (a == "-load" && i + 1 < argc) {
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
    b.dut->up_words = unsigned(upload);
    if (load) std::printf("another reader on the memory: load %d\n", load);
    bool ok = true;
    for (auto& [name, seed] : todo) ok &= run(b, name, seed, out_dir, cutting);
    if (cutting.vertices) ok &= runs_that_are_none(b);
    if (uint32_t want = b.skipped(), got = b.read(0x4C); got != want) {
        std::printf("the register SKIPPED reads %u, not %u\n", got, want);
        ok = false;
    }
    b.dut->final();
    std::printf("tb_render: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
