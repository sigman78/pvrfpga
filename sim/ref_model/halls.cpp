// A level of corridors and halls with a light map on every surface, made the way Quake and GLQuake make theirs, to see what
// two textures on a pixel ask of the texture cache. What matters for that and is as there: a texel to a unit of length, walls,
// floors, ceilings, trims and lamps with textures of their own; a light map for each surface, with a texel every 16 units; the
// light maps of the whole level packed in the level's order into pages of 128 x 128, so that those in view lie scattered over
// several pages among those that are not; the light from lamps, with shadows; and the surfaces that can be seen from where the
// eye is, a few hidden ones among them.
#include <algorithm>
#include <array>
#include <cmath>

#include "halls.hpp"
#include "scenes.hpp"
#include "setup.hpp"

namespace pvr {

std::vector<Record> scene_halls(unsigned seed, World& world);

namespace {

constexpr int N = HALLS_N;
constexpr double CELL = HALLS_CELL, PI = 3.14159265358979;
// '.' a corridor, 160 high; 'R' a hall, 256 high, with pillars; '#' rock.
const char* const LEVEL[N] = {
    "################",
    "#....##....#...#",
    "#.##.....#.#.#.#",
    "#.##.##..#...#.#",
    "#....######.##.#",
    "##.####RRRR.#..#",
    "#..#..RRRRR.#.##",
    "#.##.#RRRRR...##",
    "#.....RRRRR.##.#",
    "#.##.#RRRRR.#..#",
    "#.#..##.###...##",
    "#...###.#...#..#",
    "##.##...#.###.##",
    "#.......#.....##",
    "#.###.#.......##",
    "################",
};

}  // namespace

double halls_height(int c, int r) {
    if (c < 0 || r < 0 || c >= N || r >= N) return 0;
    return LEVEL[r][c] == '.' ? 160 : LEVEL[r][c] == 'R' ? 256 : 0;
}
bool halls_pillar(int c, int r) { return halls_height(c, r) == 256 && c % 2 == 0 && r % 2 == 0; }

namespace {

double height(int c, int r) { return halls_height(c, r); }
int cell_of(double p) { return int(std::floor(p / CELL)); }
bool pillar(int c, int r) { return halls_pillar(c, r); }
// Rock, a pillar, or above the ceiling.
bool blocked(double x, double y, double z) {
    int c = cell_of(x), r = cell_of(z);
    if (y >= height(c, r)) return true;
    return pillar(c, r) && std::abs(x - (c + 0.5) * CELL) < 16 && std::abs(z - (r + 0.5) * CELL) < 16;
}

struct P3 {
    double x, y, z;
};
P3 operator+(P3 a, P3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
P3 operator-(P3 a, P3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
P3 operator*(P3 a, double f) { return {a.x * f, a.y * f, a.z * f}; }
double dot(P3 a, P3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

// A rectangle: a corner, two unit vectors along its sides, their lengths, and the way it faces.
struct Face {
    P3 at, along, down, front;
    double length, depth;
    int look;                       // its texture
    double tu, tv;                  // that texture's coordinates at the corner
    std::vector<int> cells;         // the cells it is in: one, or in the joined level as many as it is joined from
    int side = -1;                  // a wall that reaches from the floor to the ceiling: which side of its cells, 0 to 3; else -1
    int page = 0, lx = 0, ly = 0;   // where its light map is
    int lw() const { return int(std::ceil(length / 16)) + 1; }
    int lh() const { return int(std::ceil(depth / 16)) + 1; }
};

struct Lamp {
    P3 at;
    double r, g, b;
};

// The textures: 12 walls (the last four 64 x 128), 4 floors, 4 ceilings, 3 trims, a pillar's, a lamp.
constexpr int WALLS = 0, FLOORS = 12, CEILINGS = 16, TRIMS = 20, PILLAR = 23, LAMP = 24, LOOKS = 25;

int grain(int u, int v, int k) { return int((unsigned(u) * 73856093u ^ unsigned(v) * 19349663u ^ unsigned(k) * 83492791u) >> 7) % 24 - 12; }

template <int K> uint16_t look_texel(int u, int v) {
    static const int tint[6][3] = {{170, 140, 105}, {140, 140, 145}, {130, 145, 110}, {175, 115, 85}, {115, 125, 150}, {165, 155, 130}};
    const int* t = tint[K % 6];
    double f = 1;                                            // seams dark, their lower edge light
    if (K < FLOORS) {
        int w = K % 3 == 0 ? 32 : K % 3 == 1 ? 64 : 16, h = K % 3 == 0 ? 16 : K % 3 == 1 ? 32 : 64, row = v / h;
        int x = (u + (K % 3 == 2 ? 0 : row % 2 * w / 2)) % w, y = v % h;
        f = x == 0 || y == 0 ? 0.45 : x == 1 || y == 1 ? 1.25 : 0.85 + 0.05 * ((u / w * 5 + row * 3 + K) % 5);
        if (K % 3 == 1 && (x - 6) * (x - 6) + (y - 6) * (y - 6) < 6) f = 1.4;      // rivets
    } else if (K < CEILINGS) {
        int s = K % 2 ? 32 : 64, x = u % s, y = v % s;
        f = x == 0 || y == 0 ? 0.5 : ((u / 32 ^ v / 32) & 1) ? 0.95 : 0.8;
    } else if (K < TRIMS) {
        f = u % 32 < 3 || v % 64 < 3 ? 0.55 : 0.75;
    } else if (K < PILLAR) {
        f = v < 2 || v > 13 ? 0.5 : (u + v) % 16 < 8 ? 1.2 : 0.7;
    } else if (K == PILLAR) {
        f = 0.7 + 0.4 * std::abs(std::sin(u * PI / 16));
    } else {
        int d = std::max(std::abs(2 * u - 63), std::abs(2 * v - 63));
        return d < 36 ? rgb565(255, 250, 225) : d < 42 ? rgb565(50, 45, 40) : rgb565(125 + grain(u, v, K), 120, 110);
    }
    auto c = [&](int i) { return std::clamp(int((t[i] + 35) * f) + grain(u, v, K), 0, 255); };
    return rgb565(c(0), c(1), c(2));
}

template <int... K> std::array<Texture, LOOKS> all_looks(World& world, std::integer_sequence<int, K...>) {
    // (In braces: in this order, one after the other in the memory.)
    return {add_texture(world, 6, K >= 8 && K < FLOORS ? 7 : K >= TRIMS && K < PILLAR ? 4 : 6, true, look_texel<K>)...};
}

}  // namespace

struct HallsLevel {
    std::vector<Face> faces;
    std::vector<Lamp> lamps;
    std::vector<std::vector<uint16_t>> pages;     // of 128 x 128 light map texels
    bool joined = false;
};

namespace {

using Level = HallsLevel;

// The light: a lamp under the ceiling of a cell.
bool has_lamp(int c, int r) { return height(c, r) == 256 ? (c % 2 == 1 && r % 2 == 1) : (c + 2 * r) % 5 == 0; }
void add_lamp(Level& l, int c, int r) {
    static const double colour[3][3] = {{1.0, 0.88, 0.65}, {0.75, 0.85, 1.0}, {1.0, 0.7, 0.45}};
    const double h = height(c, r), *k = colour[(c / 5 + r / 5 * 3) % 3];
    double strong = h == 256 ? 1.9 : 1.15;
    l.lamps.push_back({{c * CELL + CELL / 2, h - 12, r * CELL + CELL / 2}, k[0] * strong, k[1] * strong, k[2] * strong});
}

Level build() {
    Level l;
    const P3 X{1, 0, 0}, Y{0, 1, 0}, Z{0, 0, 1};
    auto area = [](int c, int r) { return c / 5 + r / 5 * 3; };      // a part of the level has its own few textures
    // A wall from `at` (its foot) along `along`, from height y0 to y1, in pieces of at most 128 high.
    auto wall = [&](P3 at, P3 along, P3 front, double length, double y0, double y1, int look, int cell, double tu) {
        int pieces = int(std::ceil((y1 - y0) / 128));
        double h = (y1 - y0) / pieces;
        for (int i = 0; i < pieces; i++) {
            double top = y1 - i * h;
            l.faces.push_back({{at.x, top, at.z}, along, Y * -1, front, length, h, look, tu, std::fmod(1024 - top, 128.0), {cell}});
        }
    };
    for (int r = 0; r < N; r++)
        for (int c = 0; c < N; c++) {
            const double h = height(c, r), x = c * CELL, z = r * CELL;
            if (h == 0) continue;
            const int cell = r * N + c, a = area(c, r);
            const bool lamp = has_lamp(c, r);
            l.faces.push_back({{x, 0, z}, X, Z, Y, CELL, CELL, FLOORS + a % 4, 0, 0, {cell}});
            l.faces.push_back({{x, h, z}, X, Z, Y * -1, CELL, CELL, lamp ? LAMP : CEILINGS + a % 4, 0, 0, {cell}});
            if (lamp) add_lamp(l, c, r);
            const struct { int dc, dr; P3 foot, along, front; } sides[4] = {
                {0, -1, {x, 0, z}, X, Z}, {0, 1, {x, 0, z + CELL}, X, Z * -1}, {-1, 0, {x, 0, z}, Z, X}, {1, 0, {x + CELL, 0, z}, Z, X * -1}};
            for (const auto& s : sides) {
                const double beyond = height(c + s.dc, r + s.dr);
                const int look = WALLS + (a * 5 + (s.dr ? 1 : 0) + (c * 7 + r * 3) % 4 / 3 * 4) % 12;
                if (beyond == 0) {
                    wall(s.foot, s.along, s.front, CELL, 0, 16, TRIMS + a % 3, cell, 0);
                    wall(s.foot, s.along, s.front, CELL, 16, h, look, cell, 0);
                    if (h == 160 && (c + r) % 2 == 0) {      // a rib in the middle of the wall, 16 wide and 8 deep
                        P3 foot = s.foot + s.along * 56;
                        wall(foot + s.front * 8, s.along, s.front, 16, 0, h, PILLAR, cell, 0);
                        wall(foot, s.front, s.along * -1, 8, 0, h, PILLAR, cell, 16);
                        wall(foot + s.along * 16, s.front, s.along, 8, 0, h, PILLAR, cell, 24);
                    }
                } else if (beyond < h) {
                    wall(s.foot, s.along, s.front, CELL, beyond, h, look, cell, 0);
                }
            }
            if (pillar(c, r)) {
                P3 m{x + CELL / 2, 0, z + CELL / 2};
                wall(m + P3{-16, 0, -16}, X, Z * -1, 32, 0, h, PILLAR, cell, 0);
                wall(m + P3{-16, 0, 16}, X, Z, 32, 0, h, PILLAR, cell, 0);
                wall(m + P3{-16, 0, -16}, Z, X * -1, 32, 0, h, PILLAR, cell, 0);
                wall(m + P3{16, 0, -16}, Z, X, 32, 0, h, PILLAR, cell, 0);
            }
        }
    return l;
}

// The light maps of the level's faces: their places in the pages, and the light.
Level lit(Level l) {
    // Places for the light maps, by GLQuake's rule: over the skyline of a page, where it is lowest.
    std::vector<std::array<int, 128>> skyline;
    for (Face& f : l.faces) {
        const int w = f.lw(), h = f.lh();
        for (size_t p = 0;; p++) {
            if (p == skyline.size()) skyline.push_back({}), l.pages.emplace_back(128 * 128, uint16_t(0));
            int best = 128, at = -1;
            for (int i = 0; i + w <= 128; i++) {
                int top = *std::max_element(skyline[p].begin() + i, skyline[p].begin() + i + w);
                if (top < best) best = top, at = i;
            }
            if (at < 0 || best + h > 128) continue;
            std::fill_n(skyline[p].begin() + at, w, best + h);
            f.page = int(p), f.lx = at, f.ly = best;
            break;
        }
        // The light at each of its texels.
        for (int j = 0; j < h; j++)
            for (int i = 0; i < w; i++) {
                P3 q = f.at + f.along * std::clamp(i * 16.0, 0.5, f.length - 0.5) + f.down * std::clamp(j * 16.0, 0.5, f.depth - 0.5) + f.front * 1.5;
                double light[3] = {0.13, 0.13, 0.16};
                for (const Lamp& lamp : l.lamps) {
                    P3 to = lamp.at - q;
                    double d = std::sqrt(dot(to, to)), facing = dot(to, f.front) / d;
                    if (d > 700 || facing <= 0) continue;
                    bool dark = false;
                    for (double s = 4; s < d && !dark; s += 6) {
                        P3 b = q + to * (s / d);
                        dark = blocked(b.x, b.y, b.z);
                    }
                    if (dark) continue;
                    double k = (0.25 + 0.75 * facing) / (1 + d * d / (150.0 * 150.0)) * (1 - d / 700);
                    light[0] += lamp.r * k, light[1] += lamp.g * k, light[2] += lamp.b * k;
                }
                auto c = [&](int n) { return f.look == LAMP ? 255 : int(255 * std::min(1.0, light[n])); };
                l.pages[size_t(f.page)][size_t((f.ly + j) * 128 + f.lx + i)] = rgb565(c(0), c(1), c(2));
            }
    }
    return l;
}

// The same level with fewer, larger surfaces: floors and ceilings joined to rectangles, walls to runs, all as far as the texture
// goes, and a wall from top to bottom in one piece. Where a long edge meets the ends of several short ones, rounding leaves
// single pixels between them where nothing is drawn. A wall's trim and the wall above it end at the same places for that, and
// floors and ceilings go on for half a unit behind the walls.
Level build_joined() {
    Level l;
    l.joined = true;
    const P3 X{1, 0, 0}, Y{0, 1, 0}, Z{0, 0, 1};
    constexpr double MORE = 0.5;
    auto area = [](int c, int r) { return c / 5 + r / 5 * 3; };
    for (int r = 0; r < N; r++)
        for (int c = 0; c < N; c++)
            if (height(c, r) > 0 && has_lamp(c, r)) add_lamp(l, c, r);

    for (int up = 0; up < 2; up++) {
        // What has to be equal for two cells to be joined: the texture and the height. 0: nothing to draw, or drawn.
        std::array<int, N * N> kind{};
        auto at = [&](int c, int r) -> int& { return kind[size_t(r * N + c)]; };
        for (int r = 0; r < N; r++)
            for (int c = 0; c < N; c++)
                if (double h = height(c, r); h > 0)
                    at(c, r) = up ? int(h) * 100 + (has_lamp(c, r) ? LAMP : CEILINGS + area(c, r) % 4) : 100 + FLOORS + area(c, r) % 4;
        for (;;) {
            // The largest rectangle there is.
            int most = 0, bc = 0, br = 0, bw = 0, bh = 0;
            for (int r = 0; r < N; r++)
                for (int c = 0; c < N; c++) {
                    if (!at(c, r)) continue;
                    int wide = N - c;
                    for (int h = 1; r + h <= N && wide; h++) {
                        int w = 0;
                        while (w < wide && at(c + w, r + h - 1) == at(c, r)) w++;
                        wide = w;
                        if (w * h > most) most = w * h, bc = c, br = r, bw = w, bh = h;
                    }
                }
            if (!most) break;
            const int look = at(bc, br) % 100;
            Face f{{bc * CELL - MORE, up ? height(bc, br) : 0, br * CELL - MORE}, X, Z, up ? Y * -1 : Y, bw * CELL + 2 * MORE, bh * CELL + 2 * MORE, look, -MORE, -MORE, {}};
            for (int r = br; r < br + bh; r++)
                for (int c = bc; c < bc + bw; c++) f.cells.push_back(r * N + c), at(c, r) = 0;
            l.faces.push_back(f);
        }
    }

    // A wall from `foot`, from height y0 to y1. Its texture's rows are where build() has them.
    auto wall = [&](P3 foot, P3 along, P3 front, double length, double y0, double y1, int look, std::vector<int> cells, double tu, int side) {
        Face f{{foot.x, y1, foot.z}, along, Y * -1, front, length, y1 - y0, look, tu, std::fmod(1024 - y1, 128.0), std::move(cells)};
        f.side = side;
        l.faces.push_back(f);
    };
    for (int side = 0; side < 4; side++) {
        const int dc = side == 2 ? -1 : side == 3 ? 1 : 0, dr = side == 0 ? -1 : side == 1 ? 1 : 0;
        const P3 along = dr ? X : Z, front = dr ? Z * -dr : X * -dc;
        for (int line = 0; line < N; line++)
            for (int i = 0; i < N;) {
                struct Kind {
                    double from, to;
                    int look, trim;
                    bool operator==(const Kind&) const = default;
                };
                auto cell = [&](int k) { return dr ? std::pair{k, line} : std::pair{line, k}; };
                auto kind = [&](int k) {
                    auto [c, r] = cell(k);
                    const double h = height(c, r), beyond = height(c + dc, r + dr);
                    if (beyond >= h) return Kind{0, 0, 0, 0};
                    return Kind{beyond == 0 ? 16 : beyond, h, WALLS + (area(c, r) * 5 + (dr ? 1 : 0) + (c * 7 + r * 3) % 4 / 3 * 4) % 12, beyond == 0 ? TRIMS + area(c, r) % 3 : 0};
                };
                const Kind k = kind(i);
                int end = i + 1;
                std::vector<int> cells;
                while (end < N && kind(end) == k) end++;
                for (int n = i; n < end; n++) {
                    auto [c, r] = cell(n);
                    cells.push_back(r * N + c);
                }
                auto [c, r] = cell(i);
                const P3 foot{(c + (dc > 0)) * CELL, 0, (r + (dr > 0)) * CELL};
                const double length = (end - i) * CELL;
                i = end;
                if (k.to == 0) continue;
                wall(foot, along, front, length, k.from, k.to, k.look, cells, 0, k.trim ? side : -1);
                if (!k.trim) continue;
                wall(foot, along, front, length, 0, 16, k.trim, cells, 0, side);
                for (int one : cells) {
                    const int cc = one % N, rr = one / N;
                    if (height(cc, rr) != 160 || (cc + rr) % 2) continue;
                    P3 at = P3{(cc + (dc > 0)) * CELL, 0, (rr + (dr > 0)) * CELL} + along * 56;
                    wall(at + front * 8, along, front, 16, 0, 160, PILLAR, {one}, 0, -1);
                    wall(at, front, along * -1, 8, 0, 160, PILLAR, {one}, 16, -1);
                    wall(at + along * 16, front, along, 8, 0, 160, PILLAR, {one}, 24, -1);
                }
            }
    }
    for (int r = 0; r < N; r++)
        for (int c = 0; c < N; c++) {
            if (!pillar(c, r)) continue;
            P3 m{c * CELL + CELL / 2, 0, r * CELL + CELL / 2};
            const double h = height(c, r);
            wall(m + P3{-16, 0, -16}, X, Z * -1, 32, 0, h, PILLAR, {r * N + c}, 0, -1);
            wall(m + P3{-16, 0, 16}, X, Z, 32, 0, h, PILLAR, {r * N + c}, 0, -1);
            wall(m + P3{-16, 0, -16}, Z, X * -1, 32, 0, h, PILLAR, {r * N + c}, 0, -1);
            wall(m + P3{16, 0, -16}, Z, X, 32, 0, h, PILLAR, {r * N + c}, 0, -1);
        }
    return l;
}

const std::vector<uint16_t>* page_now = nullptr;
uint16_t page_texel(int u, int v) { return (*page_now)[size_t(v * 128 + u)]; }

struct Corner {
    P3 e;                // right, up, ahead
    double u, v, lu, lv;
};

// The part of a flat shape on the side of a plane where `inside` is not below 0.
template <class Inside> std::vector<Corner> cut(const std::vector<Corner>& shape, Inside inside) {
    std::vector<Corner> out;
    for (size_t i = 0; i < shape.size(); i++) {
        const Corner &p = shape[i], &q = shape[(i + 1) % shape.size()];
        const double dp = inside(p.e), dq = inside(q.e);
        if (dp >= 0) out.push_back(p);
        if ((dp >= 0) != (dq >= 0)) {
            double t = dp / (dp - dq);
            auto mid = [&](double a, double b) { return a + (b - a) * t; };
            out.push_back({p.e + (q.e - p.e) * t, mid(p.u, q.u), mid(p.v, q.v), mid(p.lu, q.lu), mid(p.lv, q.lv)});
        }
    }
    return out;
}

// What can be seen from a place, by rays along the floor: rock is all that hides anything, and it goes from floor to ceiling.
struct Seen {
    std::array<bool, N * N> cell{};
    std::array<std::array<bool, 4>, N * N> wall{};
    void ray(const P3& from, double dx, double dz) {       // from cell to cell
        int c = cell_of(from.x), r = cell_of(from.z);
        while (height(c, r) > 0) {
            cell[size_t(r * N + c)] = true;
            double tx = dx > 0 ? ((c + 1) * CELL - from.x) / dx : dx < 0 ? (c * CELL - from.x) / dx : 1e30;
            double tz = dz > 0 ? ((r + 1) * CELL - from.z) / dz : dz < 0 ? (r * CELL - from.z) / dz : 1e30;
            const int side = tx < tz ? (dx > 0 ? 3 : 2) : (dz > 0 ? 1 : 0);
            wall[size_t(r * N + c)][size_t(side)] = true;
            (side == 3 ? c : side == 2 ? c : r) += side == 3 || side == 1 ? 1 : -1;
        }
    }
};

}  // namespace

const HallsLevel& halls_level(bool joined) {
    if (joined) {
        static const Level level = lit(build_joined());
        return level;
    }
    static const Level level = lit(build());
    return level;
}

HallsMaps halls_textures(const HallsLevel& level, World& world) {
    const std::array<Texture, LOOKS> looks = all_looks(world, std::make_integer_sequence<int, LOOKS>());
    HallsMaps maps{{looks.begin(), looks.end()}, {}};
    for (const auto& p : level.pages) page_now = &p, maps.pages.push_back(add_texture(world, 7, 7, false, page_texel));
    return maps;
}

std::vector<Record> halls_draw(const HallsLevel& level, const HallsMaps& maps, const HallsEye& eye, const HallsHow& how) {
    const P3 from{eye.x, eye.y, eye.z};
    const double yaw = eye.yaw * PI / 180, pitch = eye.pitch * PI / 180, roll = eye.roll * PI / 180;
    const double focal = SCREEN_W / 2.0, near = how.near, far = 4096;   // 90 degrees across
    const P3 flat{std::sin(yaw), 0, std::cos(yaw)}, level_right{std::cos(yaw), 0, -std::sin(yaw)};
    const P3 ahead = flat * std::cos(pitch) + P3{0, -std::sin(pitch), 0}, level_up = flat * std::sin(pitch) + P3{0, std::cos(pitch), 0};
    const P3 right = level_right * std::cos(roll) - level_up * std::sin(roll), up = level_up * std::cos(roll) + level_right * std::sin(roll);

    Seen seen;
    if (level.joined) {
        // As far to the sides as the screen's corners look, and all around if one of them looks backwards.
        double most = 0;
        for (int i = 0; i < 4; i++) {
            P3 d = ahead + right * (i & 1 ? 1 : -1) + up * ((i & 2 ? 1 : -1) * double(SCREEN_H) / SCREEN_W);
            double on = dot(d, flat);
            most = on < 0.05 ? 1e9 : std::max(most, std::abs(dot(d, level_right)) / on);
            if (most >= 1e9) break;
        }
        const double wide = most >= 1e9 ? PI : std::atan(most) + 0.01;
        for (double a = -wide; a <= wide; a += 0.0015) {
            P3 d = flat * std::cos(a) + level_right * std::sin(a);
            seen.ray(from, d.x, d.z);
        }
    } else {
        // The cells that can be seen: rays from the eye over the whole width.
        for (int i = -260; i <= 260; i++) {
            P3 d = flat + right * (i / 240.0);
            double n = std::sqrt(dot(d, d));
            for (double s = 0; s < 3000; s += 4) {
                int c = cell_of(from.x + d.x / n * s), r = cell_of(from.z + d.z / n * s);
                if (height(c, r) == 0) break;
                seen.cell[size_t(r * N + c)] = true;
            }
        }
    }

    std::vector<Record> first, second;
    for (const Face& f : level.faces) {
        if (dot(from - f.at, f.front) <= 0) continue;
        if (std::none_of(f.cells.begin(), f.cells.end(), [&](int c) { return f.side < 0 ? seen.cell[size_t(c)] : seen.wall[size_t(c)][size_t(f.side)]; })) continue;
        std::vector<Corner> shape;
        for (int i = 0; i < 4; i++) {
            double a = i == 1 || i == 2 ? f.length : 0, d = i >= 2 ? f.depth : 0;
            P3 p = f.at + f.along * a + f.down * d - from;
            shape.push_back({{dot(p, right), dot(p, up), dot(p, ahead)}, f.tu + a, f.tv + d, f.lx + 0.5 + a / 16, f.ly + 0.5 + d / 16});
        }
        shape = cut(shape, [&](P3 e) { return e.z - near; });
        if (level.joined) {
            // At the screen's sides too, before it is made triangles: submit() would do it for each of them, with more vertices.
            const double tall = double(SCREEN_H) / SCREEN_W;
            shape = cut(shape, [](P3 e) { return e.z - e.x; });
            shape = cut(shape, [](P3 e) { return e.z + e.x; });
            shape = cut(shape, [&](P3 e) { return e.z * tall - e.y; });
            shape = cut(shape, [&](P3 e) { return e.z * tall + e.y; });
        }
        if (shape.size() < 3) continue;
        Material wall, light;
        wall.texture = light.texture = true;
        wall.tex = maps.looks[size_t(f.look)], wall.trilinear = how.trilinear;
        light.tex = maps.pages[size_t(f.page)], light.mip = light.trilinear = false;
        light.blend = BLEND_MODULATE, light.depth_func = DEPTH_EQUAL, light.depth_write = false;
        light.pair = 1;
        if (how.lit && how.at_once) wall.second = std::make_shared<Material>(light);
        std::vector<Vertex> a, b;
        for (const Corner& c : shape) {
            Vertex v{SCREEN_W / 2 + focal * c.e.x / c.e.z, SCREEN_H / 2 - focal * c.e.y / c.e.z, far * (c.e.z - near) / (c.e.z * (far - near)), 255, 255, 255, c.u, c.v, c.e.z, c.lu, c.lv};
            if (level.joined) v.x = std::clamp(v.x, 0.0, double(SCREEN_W)), v.y = std::clamp(v.y, 0.0, double(SCREEN_H));
            a.push_back(v);
            v.u = c.lu, v.v = c.lv;
            b.push_back(v);
        }
        for (size_t i = 1; i + 1 < shape.size(); i++) {
            submit(first, a[0], a[i], a[i + 1], false, wall);
            if (how.lit && !how.at_once) submit(second, b[0], b[i], b[i + 1], true, light);
        }
    }
    first.insert(first.end(), second.begin(), second.end());
    return first;
}

namespace {

struct Eye {
    double c, r, yaw, pitch;      // in cells; 0 looks along the rows downward, 90 along the columns to the right
};
const Eye EYES[8] = {
    {1.5, 13.5, 90, 0},      // along the lower corridor
    {1.5, 6.4, 8, 4},        // down the long one on the left, a little to the side
    {0.95 + 0.4, 8.5, 90, 0},  // through the opening into the hall
    {6.4, 9.6, 145, -6},     // in the hall, from corner to corner, upwards
    {10.7, 5.4, 235, 12},    // the same from the other side, downwards
    {13.6, 13.6, 262, 2},    // the low hall at the bottom right
    {4.5, 1.3, 25, 0},       // a crossing at the top
    {2.5, 13.75, 160, 5},    // close to a wall
};

}  // namespace

// The seed: its last digit, 1 to 8, is where the eye is. Tens: 0 the light maps as a second pass, 1 none; plus 2: the walls
// bilinear with the nearest MIP level, not trilinear; plus 4: the light maps as the walls' second texture.
std::vector<Record> scene_halls(unsigned seed, World& world) {
    const Eye& eye = EYES[(seed % 10 + 7) % 8];
    const HallsLevel& level = halls_level(false);
    const HallsMaps maps = halls_textures(level, world);
    return halls_draw(level, maps, {eye.c * CELL, 72, eye.r * CELL, eye.yaw, eye.pitch}, {.lit = !(seed / 10 & 1), .at_once = (seed / 10 & 4) != 0, .trilinear = !(seed / 10 & 2)});
}

}  // namespace pvr
