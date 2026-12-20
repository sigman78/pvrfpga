// The host's part: from three corners to a record (format.hpp). Not hardware.
#pragma once
#include <optional>
#include <vector>

#include "format.hpp"

namespace pvr {

struct Corner {
    int x, y;      // sixteenths of a pixel, 0 .. COORD_MAX
    int z;         // 1 .. 65534
    int r = 255, g = 255, b = 255;   // 0 .. 255
};

// The record of a triangle, or nothing if it has no area or no pixel's centre
// can be in it. The corners may come in either winding.
std::optional<Record> setup(Corner c0, Corner c1, Corner c2, bool translucent = false);

// A corner before it is cut to the screen and rounded to sixteenths.
struct Point {
    double x, y;   // pixels
    double z;      // 0 .. 1, nearer is smaller
    double r = 255, g = 255, b = 255;   // 0 .. 255
};

// Cuts the triangle to the screen, rounds, and appends the records of what is
// left (0 to 5 triangles) to `out`. Returns how many it appended.
int submit(std::vector<Record>& out, Point p0, Point p1, Point p2, bool translucent = false);
// The same with one colour for the three corners.
int submit(std::vector<Record>& out, Point p0, Point p1, Point p2, uint16_t colour, bool translucent = false);

inline uint16_t rgb565(int r, int g, int b) { return uint16_t(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)); }

}  // namespace pvr
