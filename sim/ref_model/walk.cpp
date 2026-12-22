#include "walk.hpp"

#include <algorithm>
#include <cstdio>

namespace pvr {
namespace {

constexpr int BLOCK = 8, BLOCKS = TILE / BLOCK;

// A triangle in a tile: which pixels are inside, and their depths.
struct InTile {
    const Record* r;
    int x0, x1, y0, y1;                       // the box in the tile, widened to quads at its start
    std::array<bool, TILE * TILE> inside{};
    std::array<uint16_t, TILE * TILE> depth{};
    int32_t e[3], ex[3], ey[3];
    bool any = false;
    int64_t z_at = 0;                         // the plane, not wrapped, at pixel (ax, ay)
    int ax = 0, ay = 0;
    int nearest = 65535;                      // over its pixels in the tile

    InTile(const Record& rec, int tx, int ty) : r(&rec) {
        for (int i = 0; i < 3; i++) {
            ex[i] = 16 * rec.a(i);
            ey[i] = 16 * rec.b(i);
            e[i] = rec.e0(i) + ex[i] * (TILE * tx) + ey[i] * (TILE * ty);
        }
        uint32_t z = rec.z0() + rec.dzdx() * uint32_t(TILE * tx) + rec.dzdy() * uint32_t(TILE * ty);
        x0 = std::max(rec.xmin() - TILE * tx, 0) & ~1, x1 = std::min(rec.xmax() - TILE * tx, TILE - 1);
        y0 = std::max(rec.ymin() - TILE * ty, 0) & ~1, y1 = std::min(rec.ymax() - TILE * ty, TILE - 1);
        for (int y = 0; y < TILE; y++) {
            for (int x = 0; x < TILE; x++) {
                bool in = x >= x0 && x <= x1 && y >= y0 && y <= y1;
                for (int i = 0; i < 3 && in; i++) in = edge(i, x, y) >= 0;
                if (!in) continue;
                uint32_t zz = z + rec.dzdx() * uint32_t(x) + rec.dzdy() * uint32_t(y);
                inside[size_t(y * TILE + x)] = true;
                depth[size_t(y * TILE + x)] = uint16_t(zz >> 16);
                nearest = std::min(nearest, int(zz >> 16));
                if (!any) any = true, z_at = zz, ax = x, ay = y;   // inside, the plane's value is in range
            }
        }
    }
    int32_t edge(int i, int x, int y) const { return e[i] + ex[i] * x + ey[i] * y; }
    // The plane at a pixel of the tile, not wrapped: outside 0 .. 65535 where the 32 bits a pixel's depth is
    // taken from would have wrapped.
    int64_t plane(int x, int y) const {
        return (z_at + int64_t(int32_t(r->dzdx())) * (x - ax) + int64_t(int32_t(r->dzdy())) * (y - ay)) >> 16;
    }
};

void run(WalkCount& c, const std::vector<const InTile*>& order) {
    std::array<uint16_t, TILE * TILE> depth;
    depth.fill(DEPTH_FAR);
    std::array<int, BLOCKS * BLOCKS> word;
    word.fill(DEPTH_FAR);

    for (const InTile* t : order) {
        const Record& r = *t->r;
        for (int by = 0; by < BLOCKS; by++) {
            for (int bx = 0; bx < BLOCKS; bx++) {
                int left = bx * BLOCK, top = by * BLOCK, right = left + BLOCK - 1, bottom = top + BLOCK - 1;
                // The quads of the box in this block.
                int qx0 = std::max(t->x0, left), qx1 = std::min(t->x1, right), qy0 = std::max(t->y0, top), qy1 = std::min(t->y1, bottom);
                if (qx0 > qx1 || qy0 > qy1) continue;
                int quads = ((qx1 - qx0) / 2 + 1) * ((qy1 - qy0) / 2 + 1);
                c.box += uint64_t(quads);
                c.blocks++;

                bool out = false;
                for (int i = 0; i < 3; i++) {
                    out |= t->edge(i, left, top) < 0 && t->edge(i, right, top) < 0 && t->edge(i, left, bottom) < 0 &&
                           t->edge(i, right, bottom) < 0;
                }
                bool all = true, some = false;
                int farthest = 0, exact = 0;
                for (int y = top; y <= bottom; y++) {
                    for (int x = left; x <= right; x++) {
                        size_t p = size_t(y * TILE + x);
                        exact = std::max(exact, int(depth[p]));
                        all &= t->inside[p];
                        if (t->inside[p]) some = true, farthest = std::max(farthest, int(t->depth[p]));
                    }
                }
                if (!out) {
                    c.edges += uint64_t(quads);
                    for (int qy = qy0; qy <= qy1; qy += 2) {
                        int first = -1, last = -1;
                        for (int qx = qx0; qx <= qx1; qx += 2) {
                            bool hit = false;
                            for (int k = 0; k < 4; k++) hit |= t->inside[size_t((qy + (k >> 1)) * TILE + qx + (k & 1))];
                            if (hit) first = first < 0 ? qx : first, last = qx;
                        }
                        if (first >= 0) c.rows += uint64_t((last - first) / 2 + 1);
                    }
                    // Its nearest depth in the block: the plane at the corner its steps point away from.
                    // That says something only if the plane does not wrap anywhere in the block: its
                    // farthest corner is in range too. (A triangle thinner than a pixel has steps of any
                    // size, and its pixels' depths are whatever the low 32 bits give.)
                    bool right_down = int32_t(r.dzdx()) >= 0, down = int32_t(r.dzdy()) >= 0;
                    int64_t nearest = 0, far_corner = 0;
                    if (t->any) {
                        nearest = t->plane(right_down ? left : right, down ? top : bottom);
                        far_corner = t->plane(right_down ? right : left, down ? bottom : top);
                    }
                    bool sound = !r.always() && t->any && nearest >= 0 && far_corner <= 65535;
                    c.unsound += !r.always() && t->any && !sound;
                    int tie = r.depth_func() == DEPTH_LEQUAL || r.depth_func() == DEPTH_EQUAL;   // as near is enough to win
                    bool hidden_cheap = sound && nearest >= word[size_t(by * BLOCKS + bx)] + tie;
                    bool hidden_exact = sound && nearest >= exact + tie;
                    if (!hidden_cheap) c.cheap += uint64_t(quads);
                    if (!hidden_exact) c.exact += uint64_t(quads);
                    if (hidden_cheap || hidden_exact) {
                        for (int y = top; y <= bottom; y++)
                            for (int x = left; x <= right; x++) {
                                size_t p = size_t(y * TILE + x);
                                if (t->inside[p] && r.wins(t->depth[p], depth[p])) {
                                    if (c.wrong < 6)
                                        std::fprintf(stderr, "wrong: box %d..%d x %d..%d, steps %d %d, pixel %d,%d depth %d, corner says %lld, word %d exact %d, anchor %d,%d z %lld\n",
                                                     t->x0, t->x1, t->y0, t->y1, int32_t(r.dzdx()), int32_t(r.dzdy()), x, y, t->depth[p], (long long)nearest,
                                                     word[size_t(by * BLOCKS + bx)], exact, t->ax, t->ay, (long long)t->z_at);
                                    c.wrong++; y = bottom; break;
                                }
                            }
                    }
                }

                // What the triangle does to the block, and to the block's word.
                for (int y = top; y <= bottom; y++) {
                    for (int x = left; x <= right; x++) {
                        size_t p = size_t(y * TILE + x);
                        if (t->inside[p] && r.wins(t->depth[p], depth[p]) && !r.no_write()) depth[p] = t->depth[p];
                    }
                }
                int& w = word[size_t(by * BLOCKS + bx)];
                if (!r.no_write() && r.depth_func() != DEPTH_EQUAL) {
                    if (r.always()) {
                        if (all) w = farthest;
                        else if (some) w = std::max(w, farthest);   // it may have put a farther depth where a nearer one was
                    } else if (all) {
                        w = std::min(w, farthest);
                    }
                }
            }
        }
    }
}

}   // namespace

void WalkStudy::tile(const std::vector<Record>& pb, const std::vector<uint16_t>& list, int tx, int ty) {
    std::vector<InTile> all;
    all.reserve(list.size());
    for (uint16_t n : list) all.emplace_back(pb[n], tx, ty);
    std::vector<const InTile*> order;
    for (const InTile& t : all) order.push_back(&t);
    run(given, order);
    // Nearest first, among the triangles between two that do not write or are not tested for "nearer".
    auto plain = [](const InTile* t) { return t->r->depth_func() == DEPTH_LESS && !t->r->no_write(); };
    for (size_t i = 0; i < order.size();) {
        if (!plain(order[i])) { i++; continue; }
        size_t j = i;
        while (j < order.size() && plain(order[j])) j++;
        std::stable_sort(order.begin() + long(i), order.begin() + long(j),
                         [](const InTile* a, const InTile* b) { return a->nearest < b->nearest; });
        i = j;
    }
    run(sorted, order);
}

}   // namespace pvr
