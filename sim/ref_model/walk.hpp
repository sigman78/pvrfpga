// A study, not the hardware: how many quads Pass 2A would visit with other
// ways to walk a tile by blocks of 8 x 8 pixels. `cheap` was chosen and
// built (rtl/tile/tile_hsr.sv; docs/design.md, "The walk by blocks"); the
// image and the hardware's counters are pipeline.cpp's. The rest is kept for the two
// variants that are still open: `rows`, and nearest first.
//
// The variants, each for a tile's triangles in the order given and again
// with them nearest first (triangles that test and write depth, sorted
// between those that do not, which keep their places):
//
//   box      as it was before: every quad of the bounding box in the tile
//   edges    a block is left out if one edge function is negative at all
//            four of its corner pixels
//   rows     edges, and in a block a row of quads from its first to its
//            last quad with a pixel inside
//   cheap    edges, and a block is left out if the triangle's nearest depth
//            in it (the plane at a corner pixel) is not nearer than the
//            block's word; only where the plane is within 0 .. 65535 at the
//            block's nearest and farthest corner, so that no pixel's depth
//            has wrapped. The word is lowered only by a triangle that
//            covers all 64 pixels
//   exact    the same with the block's word the farthest depth of its 64
//            pixels at that moment
//
// A block looked at costs a step as well: `blocks` is how many.
#pragma once
#include <array>
#include <cstdint>
#include <vector>

#include "format.hpp"

namespace pvr {

struct WalkCount {
    uint64_t box = 0, blocks = 0, edges = 0, rows = 0, cheap = 0, exact = 0;
    uint64_t unsound = 0; // blocks where the depth plane leaves 0 .. 65535 at a corner: no depth test of the block there
    uint64_t wrong = 0;   // blocks left out by depth in which the triangle would have won a pixel: has to be 0
};

struct WalkStudy {
    WalkCount given, sorted;
    // One tile's triangles (numbers into pb), in list order.
    void tile(const std::vector<Record>& pb, const std::vector<uint16_t>& list, int tx, int ty);
};

}   // namespace pvr
