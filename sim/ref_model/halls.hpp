// The level of the scene `halls` (halls.cpp), for the scene that walks through it, `stroll` (stroll.cpp).
#pragma once
#include <vector>

#include "format.hpp"
#include "pipeline.hpp"

namespace pvr {

inline constexpr int HALLS_N = 16;             // cells across and down
inline constexpr double HALLS_CELL = 128;      // a cell's side
double halls_height(int c, int r);             // of the cell's ceiling: 160 a corridor, 256 a hall, 0 rock
bool halls_pillar(int c, int r);               // one in the cell's middle, 32 x 32

struct HallsLevel;
// Two of the same level. As built: every cell has surfaces of its own, which is what the scene `halls` measures. Joined:
// neighbouring surfaces in one plane with one texture are one, for fewer vertices a frame: a frame has to go over the link.
const HallsLevel& halls_level(bool joined);

struct HallsMaps {
    std::vector<Texture> looks, pages;         // the textures and the light maps
};
HallsMaps halls_textures(const HallsLevel& level, World& world);

struct HallsEye {
    double x, y, z;                            // y upwards, the floor at 0
    double yaw = 0, pitch = 0, roll = 0;       // degrees: yaw 0 looks along +z, 90 along +x; pitch above 0 is down; roll above 0 leans to the right
};
struct HallsHow {
    bool lit = true, at_once = true;           // with light maps, and those as the second texture (else a second pass)
    bool trilinear = true;
    double near = 4;                           // the near plane
};
std::vector<Record> halls_draw(const HallsLevel& level, const HallsMaps& maps, const HallsEye& eye, const HallsHow& how);

}  // namespace pvr
