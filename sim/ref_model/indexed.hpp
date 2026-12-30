// A frame as vertices, triangles, materials and tile lists, and triangle
// set-up as the board is to do it. (docs/goal-10k-tri.md, "A cap of 4,096
// triangles and a fast link". A proposal being measured: no hardware reads
// this format yet, and render() with records stays what the hardware is held
// to.)
//
// The PC transforms, clips, rounds and culls as before, and then sends, in
// place of two finished records a triangle:
//
//   vertices    each once, however many triangles share it
//   triangles   three vertex numbers and a material number
//   materials   modes and texture, a table of up to 256
//   tile lists  one after the other, each as long as its tile needs, found
//               by 301 offsets
//
// The board works a triangle's edge functions, its depth plane and (for the
// triangles that are visible) its six attribute planes out of the vertices,
// in whole numbers.
//
// The frame's words in the memory, in this order:
//
//   4            how many vertices ([12:0]; [15] they are of 12 words, not 9), triangles,
//                materials, list entries
//   3 a vertex   positions: [13:0] x, [27:14] y (sixteenths of a pixel),
//                [43:28] depth, [47:44] e (below)
//   6 a vertex   attributes: [23:0] q, [47:24] s, [71:48] t (signed),
//                [79:72] red, [87:80] green, [95:88] blue
//   or 9         and [115:96] s2, [135:116] t2 (signed: the upper 20 of 24 bits), a second
//                pair as s and t, [143:136] the vertex alpha (255 in the short ones)
//   3 a triangle [11:0] vertex and [15:12] four bits of the material, three
//                times: the material's low four, its high four, nothing
//   8 a material [0] texture [1] filtered [2] mipmapping enabled [3] trilinear [4] fog
//                [5] dithering [6] no depth test [7] no depth write [8] the
//                texture has MIP levels [9] vertex colour and vertex alpha in perspective, with a texture
//                or without (the vertices' q and e count then)
//                [11:10] culling (0 none, 1 triangles of negative area as
//                given, 2 of positive; positive is clockwise on the screen)
//                [12] with bit 6 the depth function: neither, nearer wins; [6]
//                alone, always; [12] alone, nearer or equal; both, only equal;
//                then 16 bits `lod`: with mipmapping enabled the LOD bias
//                (sixteenths of a level, signed), else the fixed level times 16;
//                then [23:0] the texture's address, [27:24], [31:28] the
//                logarithms of its width and height;
//                then [1:0], [3:2] what is seen beyond the texture's sides,
//                across and down (0 it repeats, 1 its edge goes on, 2 it is
//                mirrored), [5:4] what a texel's word is (0 RGB565, 1 ARGB1555,
//                2 ARGB4444); of a second material: [6] which pair of the vertices'
//                coordinates, [8:7] times 1, 2, 4 or 8 (the product has to fit
//                what s and t may be: fits() says no); [9] with two textures, the vertex colour comes last;
//                then 16 bits, signed: added to the depth of each vertex, the
//                sum kept within 1 .. 65534;
//                then, for its translucent triangles, [2:0] how they go over
//                what is there (0 in its place, 1 added, 2 blended by the
//                alpha, 3 modulate, 4 modulate 2x, 5 added signed),
//                [15:8] the alpha, which the vertices' and a texel's are multiplied by, [6] but not a texel's,
//                [7] not the vertices'; for opaque ones too: [5:3] how the texture and the vertex colour
//                are combined (0 modulate, 1 modulate 2x, 2 add, 3 add signed, 4 decal, 5 the texture alone);
//                then, for the same, [7:0] the reference of the alpha test: a pixel
//                whose alpha is below it is not drawn and writes no depth (0: no
//                test). Not together with the depth function "always" and depth
//                write: fits() says no; [15:8] the second material, 0: none
//   301          where each tile's list starts among the entries; the last
//                is where they end
//   1 an entry   [11:0] the triangle, [15] it is translucent; a tile's opaque
//                entries come first, then its translucent ones in the order in
//                which they are to be drawn (an opaque entry behind a
//                translucent one is passed over)
//
// The second material. Its texture goes over the first's, by its own function and alpha (format.hpp, "Two textures"). Of
// it count the texture with its filter, MIP, wrap and format settings, `lod`, the function, the alpha and what is left out of it, and nothing else; not its own second
// material either.
//
// Positions and attributes are two tables so that a pass can have one
// without the other: Pass 2A needs positions only.
//
// A vertex's texture values. q is 1 / w as a 24-bit number with its top bit
// set and an exponent e of its own: 1 / w = q * 2^-e on a scale the PC
// chooses for the frame (e = 0 at the vertex nearest the eye). s and t are
// u * q / 4096 and v * q / 4096, with u and v in texels, so that a pixel's
// u = 4096 S / Q as before (pixel.hpp). For a triangle the board takes the
// smallest e of its three vertices and shifts the other two vertices' q, s
// and t right by the difference, all of them left by 7: Q is then 2^30 or
// more at the triangle's nearest vertex.
//
// A plane (depth, a colour, S, T, Q) through three vertex values v0, v1, v2:
//
//     across = (v1 - v0)(y2 - y0) - (v2 - v0)(y1 - y0)
//     down   = (v2 - v0)(x1 - x0) - (v1 - v0)(x2 - x0)
//     step for a pixel = 16 * across / area, 16 * down / area
//
// with the division done by a reciprocal: the area's leading zeros are
// shifted out, the reciprocal of its upper 16 bits is pixel.hpp's (the one
// the perspective division has), and the product is shifted back and rounded.
// A step is right to about one part in 2^14. The start is worked out from the
// rounded steps and vertex 0,
//
//     value(px, py) = v0 + (step_x (16 px + 8 - x0) + step_y (16 py + 8 - y0)) / 16
//
// (rounded down, low 32 bits; the steps here with four bits above their 32) so the plane is exact at vertex 0 and off by a
// step's error times the distance elsewhere. Depth and colour are in 16.16
// with half a unit added, S, T and Q whole numbers, as in format.hpp. A colour in perspective is a whole number too, (c Q + 128) >> 8
// with the vertex's Q as above.
//
// The board is to do this for each tile a triangle is in, in the tile's own
// coordinates. That gives these same words: the tile's origin is a whole
// number of pixels away, the steps do not depend on it, and step times a
// whole number of pixels is exact. So the model sets a triangle up once, as a
// record of format.hpp, and counts a set-up for each list entry.
//
// The MIP word. format.hpp's word is 16 log2 of the texels a pixel's step
// crosses at the triangle's middle, on Q's scale. With S3, T3, Q3 the sums of
// the three vertices' values and ss, ts, qs a direction's steps, that length
// is that of (ss Q3 - S3 qs, ts Q3 - T3 qs) times a constant: no division.
// The length is taken as the larger part, or 7/8 of it plus half the smaller
// if that is more (3% off at most); its logarithm as the place of its first
// 1 and a table of 16 for the four bits below it.
#pragma once
#include <array>
#include <compare>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "format.hpp"
#include "pipeline.hpp"
#include "setup.hpp"

namespace pvr {

inline constexpr int MAX_VERTICES = 4096;
inline constexpr int MAX_MATERIALS = 256;
inline constexpr int MAX_ENTRIES = 16384;      // over all the lists
inline constexpr int CULL_NONE = 0, CULL_NEGATIVE = 1, CULL_POSITIVE = 2;
inline constexpr uint16_t ENTRY_TRANSLUCENT = 0x8000;
inline constexpr int POSITION_WORDS = 3, ATTRIBUTE_WORDS = 6, ATTRIBUTE_WORDS_LONG = 9, TRIANGLE_WORDS = 3, MATERIAL_WORDS = 8;
inline constexpr int FRAME_FORMAT = 10;         // the renderer's register ID says which one it reads (5 was a prototype's)

struct IndexedVertex {
    int x = 0, y = 0;          // sixteenths of a pixel, 14 bits
    int z = 0;                 // 16 bits
    int e = 0;                 // 0 .. 15
    uint32_t q = 1 << 23;      // 24 bits
    int32_t s = 0, t = 0;      // 24 bits, signed
    int r = 255, g = 255, b = 255;
    int32_t s2 = 0, t2 = 0;    // 20 bits, signed: sixteenths of what s and t count
    int a = 255;
    auto operator<=>(const IndexedVertex&) const = default;
};

struct IndexedTriangle {
    std::array<uint16_t, 3> v{};
    uint8_t material = 0;
};

struct IndexedMaterial {
    bool texture = false, filter = false, mip = false, trilinear = false, fog = false, dither = false;
    int depth_func = DEPTH_LESS;
    bool no_write = false, tex_levels = false;
    int cull = CULL_NONE;
    int lod = 0;               // 16 bits, signed
    uint32_t tex_base = 0;
    int tex_nu = 0, tex_nv = 0;
    int wrap_u = WRAP_REPEAT, wrap_v = WRAP_REPEAT;
    int tex_format = TEX_565;
    int depth_bias = 0;        // 16 bits, signed
    int blend = BLEND_REPLACE, alpha = 0;   // for translucent triangles
    int alpha_ref = 0;         // for the same
    int second = 0;            // the number of the second material; 0: none
    int pair = 0, scale = 0;   // of a second material: its coordinates
    int combine = COMBINE_MODULATE;
    bool persp_color = false;
    bool color_last = false, no_tex_alpha = false, no_vtx_alpha = false;
    auto operator<=>(const IndexedMaterial&) const = default;
};

struct IndexedFrame {
    std::vector<IndexedVertex> vertices;
    std::vector<IndexedTriangle> triangles;
    std::vector<IndexedMaterial> materials;
    std::array<uint32_t, TILES + 1> offset{};
    std::vector<uint16_t> entries;

    bool long_vertices() const;              // a vertex has a second pair of coordinates or an alpha
    bool fits() const;                       // within the format's limits
    size_t words() const;                    // in the memory
    std::vector<uint16_t> pack() const;      // fits() must hold
    static IndexedFrame unpack(const std::vector<uint16_t>& words);
};

// ---- the PC's part ---------------------------------------------------------------

struct BuildOptions {
    bool exact = true;      // a tile gets a triangle only if the edge functions allow a pixel there; else: bounding boxes
    bool by_tile = true;    // vertices numbered in the order the tiles' lists first use them; else: as submitted
};

// The frame for the records `pb`, which submit() made while `log` was named.
// Triangle n is record n.
IndexedFrame build_indexed(const std::vector<Record>& pb, const SourceLog& log, const BuildOptions& options = {});
// The same from the triangles themselves, for who has them (sw/pvr/gpu.cpp).
IndexedFrame build_indexed(const std::vector<const Source*>& triangles, const BuildOptions& options = {});

// A frame in batches: each a frame of its own for some of the tiles, with the lists of these alone and with the vertices, triangles and
// materials that they need. What is in tiles of two batches is in both. The tiles are taken in their order until the next would be too much.
struct Batch {
    TileRun run;
    IndexedFrame frame;
};
struct CutLimits {
    int vertices = MAX_VERTICES, triangles = MAX_TRIANGLES, materials = MAX_MATERIALS, entries = MAX_ENTRIES;
};
// Throws if a tile by itself is too much.
std::vector<Batch> cut(const IndexedFrame& frame, bool columns, const CutLimits& limits);

// The tiles' lists of a frame that has its vertices, triangles and materials. `translucent`: for each triangle.
void make_lists(IndexedFrame& frame, const std::vector<bool>& translucent, bool exact);

// How many of `pb`'s first triangles a frame can hold: the scenes that give every triangle vertices of its own
// have more vertices than the format.
size_t fitting(const std::vector<Record>& pb, const SourceLog& log);

// A scene: the triangles drawn into textures before the frame (World::before), each a frame of its own, and the
// frame. `pb` is cut to what fits.
struct IndexedPass {
    IndexedFrame frame;
    Texture target;
};
struct IndexedScene {
    std::vector<IndexedPass> before;
    IndexedFrame frame;
};
IndexedScene build_indexed_scene(std::vector<Record>& pb, const World& world, const SourceLog& log, const BuildOptions& options = {});

// ---- the board's part ------------------------------------------------------------

// A cache of vertex attributes in front of the memory, counted only: lines of `line` vertices, a line's place its
// number's lowest bits.
struct VertexCacheCount {
    int line, sets;
    uint64_t lines_fetched = 0;
};

struct IndexedStats {
    Stats passes;                        // the passes' own counters
    uint64_t entries = 0;                // list entries: Pass 2A's set-ups
    uint64_t entries_culled = 0;         // of them, given up after the area's sign
    uint64_t shade_setups = 0;           // Pass 2B's set-ups: triangles not among the 16 kept
    uint64_t visible_vertices = 0;       // different vertices of the visible triangles of a tile, summed over the tiles
    uint64_t vertices_used = 0;          // different vertices of all visible triangles
    std::vector<VertexCacheCount> caches;
    // How far a plane is from a vertex's value at vertices 1 and 2 (at vertex 0 it is exact).
    double depth_error_max = 0, depth_error_sum = 0;   // depth units
    double texel_error_max = 0, texel_error_sum = 0;   // texels, S and T through Q at that vertex
    uint64_t depth_errors = 0, texel_errors = 0;       // how many went into the sums
    // The MIP level of a pixel at the middle of a triangle against the same from `against`'s records (setup.cpp's
    // word for the same triangle), sixteenths of a level.
    int lod_off_max = 0;
    double lod_off_sum = 0;
    uint64_t lods = 0;
};

// Triangle n set up: the record of format.hpp that the passes work from. Nothing if the triangle has no area, is
// culled, or no pixel's centre can be in it. With `stats`, its planes' errors are added to them.
std::optional<Record> board_setup(const IndexedFrame& frame, size_t n, IndexedStats* stats = nullptr);

Frame render_indexed(const IndexedFrame& frame, const World& world, IndexedStats* stats = nullptr,
                     const std::vector<Record>* against = nullptr);

// A frame's triangles set up (a triangle that is not drawn has an empty record), and its lists as the passes
// take them. With `stats`, entries are counted.
std::vector<Record> board_records(const IndexedFrame& frame, Lists* lists = nullptr, IndexedStats* stats = nullptr);

// A picture that another program made (sw/host/refmodel.py), in one batch or more. The file, little-endian:
//   "PVRF", u32 version (2)
//   u32 background, address of the textures, texture words, how many batches
//   u16 x texture words
//   for each batch: u32 its first tile, its last tile, 1 if it goes by columns, its words; u16 x words of the frame
struct FrameFile {
    World world;             // the background, and the textures in its memory from texture_base on
    uint32_t texture_base = 0;
    std::vector<std::pair<TileRun, std::vector<uint16_t>>> batches;
};
FrameFile read_frame_file(const std::string& path);      // throws std::invalid_argument

// The scene's passes into the textures of a copy of `world` (handed back in `after` if wanted), then its frame.
Frame render_indexed_scene(const IndexedScene& scene, const World& world, IndexedStats* stats = nullptr, World* after = nullptr);

}  // namespace pvr
