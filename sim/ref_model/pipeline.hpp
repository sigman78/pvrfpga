// The renderer's passes as the hardware has them, without clocks: each is a
// unit with its memories and the work it does on one input, and each counts
// that work.
//
//   Binner   a frame's records -> a list of triangle numbers for every tile, by
//            bounding box. Not in the hardware: the PC makes the lists (indexed.hpp),
//            and this is for scenes drawn from records alone
//   Hsr      one tile's list  -> depth and tag for its 1,024 pixels (Pass 2A)
//   Shade    tags             -> colours (Pass 2B: planes, texture, fog, blending)
//
// immediate() draws the same records in immediate mode, triangle after triangle
// into a depth buffer the size of the screen. The passes must give the same
// image, pixel for pixel.
#pragma once
#include <array>
#include <functional>
#include <cstdint>
#include <vector>

#include "format.hpp"
#include "walk.hpp"
#include "pixel.hpp"

namespace pvr {

using Frame = std::vector<uint16_t>;   // SCREEN_W * SCREEN_H colours, line after line

// What a frame is drawn with besides its triangles: the memory with the
// textures in it, and the registers that hold for the whole frame.
// Triangles drawn into a texture before the frame: the target's 2^nu x 2^nv
// pixels are written in a texture's order from target.base (one level: its
// MIP levels are passes of their own).
struct Pass {
    std::vector<Record> records;
    Texture target;
};

struct World {
    std::vector<uint16_t> mem;       // from word address 0; what is beyond reads 0
    std::vector<Pass> before;        // drawn first, in this order, each into the memory
    uint16_t background = 0x10A4;    // where no triangle is
    uint16_t fog_colour = 0;
    FogTable fog{};
    uint16_t read(uint32_t addr) const { return addr < mem.size() ? mem[addr] : 0; }
};

// The texture cache, counted only: sets of one or two blocks of `block` words, a block's set is its number's
// lowest bits. With two, a block that is fetched takes the place of the one that was not filled last. This is the rule of
// rtl/shade/rast_cache.sv, and the bench holds the RTL's fetches to it.
//
// A lookup is of up to four texels from each of two MIP levels: of one texture, or one of each of a pixel's two textures. They must be there together, so it fetches the first
// that is missing and looks again, until none is: a block of the one level can push out one of the other, which is then fetched again
// (`twice`). At most two of a lookup's blocks are of one set, one of each level, so that ends. With one block in a set it need not, so there each
// address is looked up for itself.
struct TexCache {
    int block, sets, ways;
    std::vector<uint32_t> kept;                    // block number + 1, or 0; a set's blocks side by side
    std::vector<uint8_t> filled;                   // for each set: the way filled last
    uint64_t looked = 0, fetched = 0, twice = 0;   // texels, blocks, blocks again in the same lookup
    uint64_t lookups = 0;
    uint64_t asked = 0;                            // a sum over the lookups and each one's different blocks, whatever their order;
                                                   // clear() leaves it. Two that asked for the same blocks have the same
    TexCache(int block_words, int n, int in_a_set = 1) : block(block_words), sets(n), ways(in_a_set) { clear(); }
    void clear() {
        kept.assign(size_t(sets * ways), 0);
        filled.assign(size_t(sets), 1);            // the first way is filled first
        looked = fetched = twice = lookups = 0;
    }
    bool has(uint32_t addr) const {
        uint32_t b = addr / uint32_t(block), at = b % uint32_t(sets) * uint32_t(ways);
        return kept[at] == b + 1 || kept[at + uint32_t(ways) - 1] == b + 1;
    }
    void fetch(uint32_t addr) {
        uint32_t b = addr / uint32_t(block), set = b % uint32_t(sets), way = ways == 2 ? !filled[set] : 0;
        kept[set * uint32_t(ways) + way] = b + 1;
        filled[set] = uint8_t(way);
        fetched++;
    }
    void use(uint32_t addr) { use(&addr, 1); }
    void use(const uint32_t* addr, int count) {
        looked += uint64_t(count);
        lookups++;
        for (int i = 0; i < count; i++) {
            bool before = false;
            for (int j = 0; j < i; j++) before |= addr[j] / uint32_t(block) == addr[i] / uint32_t(block);
            uint64_t x = (addr[i] / uint32_t(block) + 1) * 0x9E3779B97F4A7C15u;
            if (!before) asked += x ^ x >> 32;
        }
        if (ways == 1) {
            for (int i = 0; i < count; i++)
                if (!has(addr[i])) fetch(addr[i]);
            return;
        }
        for (int i = 0, most = 0; i < count; i++)
            if (!has(addr[i])) {
                twice += i < most;
                fetch(addr[i]);
                most = i > most ? i : most;
                i = -1;
            }
    }
};

// A pixel's colour, and the alpha that a translucent one has, from its triangle's record and the nine plane values there
// (red, green, blue, S, T, Q, the second texture's S and T, alpha), its depth and its screen position. If
// `caches` is given, every texel address is passed to each of them.
Rgba shade_colour(const Record& r, const uint32_t value[Record::PLANES], int depth, bool translucent, const World& world,
                 std::vector<TexCache>* caches = nullptr);
// An opaque triangle's, as it goes to the framebuffer.
uint16_t shade_pixel(const Record& r, const uint32_t value[Record::PLANES], int depth, int x, int y, const World& world,
                     std::vector<TexCache>* caches = nullptr);

struct Lists {
    std::array<std::vector<uint16_t>, TILES> opaque, translucent;
};

struct Binner {
    uint64_t words_read = 0;      // memory words read from the parameter buffer
    uint64_t entries = 0;         // triangle numbers appended, over all lists

    Lists run(const std::vector<Record>& pb);
};

// A pixel of a translucent triangle that Pass 2A has let through. It may still turn out hidden, or not to be
// there: Shade::tile settles that (docs/design.md, "Cut-outs").
struct Fragment {
    uint16_t number;     // the triangle
    int x, y;            // in the tile
    uint16_t depth;
    bool won;            // its depth function holds against Pass 2A's depths. Not so: it is only let through
                         // because a cut-out before it may have a pixel there that it is as near as
};

struct Hsr {
    // Four memories of 256 entries each, chosen by {y[0], x[0]}: the four
    // pixels of a 2x2 quad are one entry in each.
    // `depth` is what later triangles are tested against, `shown` the depth
    // of the visible pixel (they differ where a triangle without depth
    // write has won): fog goes by `shown`.
    std::array<std::array<uint16_t, 256>, 4> depth, shown, tag;
    // For each of the tile's 16 blocks of 8 x 8 pixels, a depth that none of
    // its pixels' `depth` is beyond: a triangle that is not nearer than that
    // anywhere in the block is not walked there.
    std::array<uint16_t, 16> farthest;
    // The tile has had a triangle with an alpha test. Pass 2A does not know which of its pixels are there, so it
    // changes no depth and no block's `farthest`.
    bool cut_outs = false;
    bool by_blocks = true;        // false: the walk as it was, every quad of the box (to compare with)

    uint64_t triangles = 0;       // list entries worked through
    uint64_t words_read = 0;      // memory words read from the parameter buffer
    uint64_t quads = 0;           // quads visited: one clock each
    uint64_t quads_over = 0;      // of those, translucent triangles'
    uint64_t blocks = 0;          // blocks looked at
    uint64_t blocks_hidden = 0;   // of those, left out because the triangle could not win a pixel there
    uint64_t quads_hit = 0;       // of those, with at least one pixel inside the triangle
    uint64_t pixels_inside = 0;   // pixels inside their triangle
    uint64_t pixels_won = 0;      // of those, nearer than what was there

    void clear();
    // Works one triangle into the tile at (tx, ty); returns the quads visited. A translucent one is tested
    // against `depth` (and changes it, if it writes depth) as any other, but leaves tags and `shown` alone: the
    // pixels it wins go to the end of `fragments`, in the order of the walk; after a cut-out, those of a triangle
    // that wins at equal depth only also where they are nearer.
    int triangle(const Record& r, uint16_t number, int tx, int ty, std::vector<Fragment>* fragments = nullptr);

    uint16_t depth_at(int x, int y) const { return shown[bank(x, y)][index(x, y)]; }
    uint16_t tag_at(int x, int y) const { return tag[bank(x, y)][index(x, y)]; }
    static int bank(int x, int y) { return (y & 1) << 1 | (x & 1); }
    static int index(int x, int y) { return (y >> 1) << 4 | (x >> 1); }
};

// Pass 2B. Two ways to get from tags to colours are counted side by side;
// the image is the same.
//
//   A  For each triangle of the list that is visible: fetch its shading record,
//      move its planes to the tile's origin, walk its bounding box in the
//      tile a pixel a clock, and colour the pixels whose tag is its number.
//      Additions only; clocks go to pixels that are not its own.
//   B  Go through the tile's 1,024 pixels once. A pixel's triangle is looked
//      up in a small cache of records moved to the tile's origin; if it is
//      not there, it is fetched and replaces the one unused for
//      longest. Every pixel's value is its plane's start plus two products
//      with a 5-bit number.
struct Shade {
    static constexpr int RECORD_CACHES = 5;
    static constexpr std::array<int, RECORD_CACHES> RECORD_CACHE_SIZE = {1, 4, 16, 64, 4096};

    uint64_t a_fetches = 0;                   // way A: records fetched (= visible triangles, summed over tiles)
    uint64_t a_pixels = 0;                    //        pixels walked
    std::array<uint64_t, RECORD_CACHES> b_fetches{}; // way B: records fetched, by size of the cache
    // As the hardware has it (rtl/tile/tile_shade.sv): 16 records, kept from
    // tile to tile, the one fetched first goes first.
    std::vector<uint16_t> hw_kept;
    uint64_t hw_fetches = 0;
    std::vector<uint16_t> hw_log;             // the triangles it fetched, in order, over the frame

    // Colours the tile at (tx, ty) from the tags in `hsr` into `frame`.
    // Returns the number of triangles that are visible.
    std::vector<TexCache> caches;             // the texture caches tried side by side
    uint64_t textured_pixels = 0;
    uint64_t fragments = 0;                   // translucent pixels shaded
    uint64_t fragments_clear = 0;             // of those, not drawn: the alpha test says no
    uint64_t fragments_hidden = 0;            // not drawn: there, but behind a pixel of a cut-out
    // The look before shading (docs/design.md, "Cut-outs"): the hardware leaves out a pixel that is behind what
    // has been written at its place by then. How much has been written by then is a matter of clocks, so it is asked for:
    // how many pixels before its own turn the n-th translucent pixel of the tile is looked at.
    // LOOK_NO: it is not looked at. LOOK_SKIP: it is left out, whatever is there (what the RTL did).
    static constexpr int LOOK_NO = -1, LOOK_SKIP = -2;
    std::function<int(int tile, size_t n)> look;   // none: no pixel is looked at
    uint64_t fragments_behind = 0;            // could be left out if every pixel were looked at in its turn: none more ever can
    uint64_t fragments_skipped = 0;           // left out; not among `fragments`
    uint64_t skipped_wrong = 0;               // left out, and would have been drawn: has to be 0

    Shade();
    // Then come the translucent `fragments`, one after the other, over the
    // tile's colours, which have 8 bits a channel until the tile is whole: only
    // then are they dithered (if the triangle that wrote the pixel last asks
    // for it) and cut to 16 bits. A fragment is drawn if its alpha is not below its triangle's reference and its
    // depth function holds against the depth last written at that pixel by one before it; if none has been,
    // `won` says so. If it is not drawn it leaves no trace.
    int tile(const std::vector<Record>& pb, const Hsr& hsr, const std::vector<Fragment>& fragments, int tx, int ty,
             const World& world, std::vector<uint16_t>& frame);
};

inline constexpr int SHADE_FETCH_CLOCKS = 2 * SHADE_FIELDS;

struct Stats {
    int triangles = 0;                         // records in the parameter buffer
    std::array<int, TILES> list_length{};      // opaque triangles a tile
    std::array<int, TILES> hsr_clocks{};       // Pass 2A, by the count below
    std::array<int, TILES> visible{};          // triangles with a visible pixel
    std::array<std::vector<uint16_t>, TILES> seen;   // which those are, in rising order
    Binner binner;
    Hsr hsr;                                   // counters only
    WalkStudy walk;                            // a study of other walks (walk.hpp); filled if `study` is set
    bool study = false;
    bool old_walk = false;                     // Pass 2A visits every quad of the box, as it did before the blocks
    Shade shade;                               // counters, but for `look`, which is taken from here
    uint64_t pixels_background = 0;
    uint64_t visible_entries = 0;              // list entries with a visible pixel: what Pass 2B fetches
    // From when the passes read records from the SDRAM; the hardware has the frame in block RAM since
    // 2026-12-21. Row changes (a row is 512 words) while Pass 2A fetches a
    // tile's triangles one after the other, if a triangle's record takes
    // 64, 32 or 16 words; and while Pass 2B fetches the visible ones.
    std::array<uint64_t, 3> hsr_row_changes{};     // records of 64, 32, 16 words
    std::array<uint64_t, 3> shade_row_changes{};
};

// An early estimate of Pass 2A's clocks for a tile, kept to compare scenes with, not what the hardware takes (that
// is measured in tb_render): 256 to clear, and for each triangle of the list 22 to read its record and
// SETUP_CLOCKS to move its edge functions and depth to the tile's origin, then one for each quad.
inline constexpr int CLEAR_CLOCKS = 256;
inline constexpr int FETCH_CLOCKS = 2 * HSR_FIELDS;
inline constexpr int SETUP_CLOCKS = 4;

// The whole frame through the passes: in each tile its opaque triangles, then
// its translucent ones in the order they were given.
// With `lists`, those are used and the binner is not run (indexed.hpp: the PC's lists).
Frame render(const std::vector<Record>& pb, const World& world, Stats* stats = nullptr, const Lists* lists = nullptr);
// Only the tiles of `run`, in its order, into `frame`, of which the rest stays as it is.
void render_run(const std::vector<Record>& pb, const World& world, const TileRun& run, Frame& frame, Stats* stats, const Lists& lists);
// One of world.before's passes by itself: the triangles through the passes, into the texture in world.mem.
void draw_into(const std::vector<Record>& pb, World& world, const Texture& target, Stats* stats = nullptr,
               const Lists* lists = nullptr);

// The same image in immediate mode.
Frame immediate(const std::vector<Record>& pb, const World& world);

}  // namespace pvr
