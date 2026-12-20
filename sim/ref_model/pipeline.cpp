#include "pipeline.hpp"

#include <algorithm>
#include <set>

namespace pvr {

Lists Binner::run(const std::vector<Record>& pb) {
    Lists lists;
    for (size_t n = 0; n < pb.size(); n++) {
        const Record& r = pb[n];
        words_read += 4;   // fields 0 and 1
        for (int ty = r.ymin() / TILE; ty <= r.ymax() / TILE; ty++) {
            for (int tx = r.xmin() / TILE; tx <= r.xmax() / TILE; tx++) {
                auto& list = r.translucent() ? lists.translucent : lists.opaque;
                list[ty * TILES_X + tx].push_back(uint16_t(n));
                entries++;
            }
        }
    }
    return lists;
}

void Hsr::clear() {
    for (auto& m : depth) m.fill(DEPTH_FAR);
    for (auto& m : tag) m.fill(TAG_NONE);
}

int Hsr::triangle(const Record& r, uint16_t number, int tx, int ty) {
    triangles++;
    words_read += 2 * HSR_FIELDS;

    // The edge functions and the depth at the tile's first pixel. The tile's
    // corner is at (32 tx, 32 ty), so each is its value at pixel (0, 0) plus
    // (A tx + B ty) * 512, or (dzdx tx + dzdy ty) * 32: small multiplications
    // by a tile number below 20, once a triangle and tile.
    int32_t e[3], ex[3], ey[3];
    for (int i = 0; i < 3; i++) {
        ex[i] = 16 * r.a(i);
        ey[i] = 16 * r.b(i);
        e[i] = r.e0(i) + ex[i] * (TILE * tx) + ey[i] * (TILE * ty);
    }
    uint32_t z = r.z0() + r.dzdx() * uint32_t(TILE * tx) + r.dzdy() * uint32_t(TILE * ty);

    // The part of the bounding box in this tile, in the tile's own
    // coordinates, widened to whole quads. A pixel of a quad that is outside
    // the box is outside the triangle, so the box needs no test of its own.
    int x0 = std::max(r.xmin() - TILE * tx, 0) & ~1, x1 = std::min(r.xmax() - TILE * tx, TILE - 1);
    int y0 = std::max(r.ymin() - TILE * ty, 0) & ~1, y1 = std::min(r.ymax() - TILE * ty, TILE - 1);

    int visited = 0;
    for (int qy = y0; qy <= y1; qy += 2) {
        for (int qx = x0; qx <= x1; qx += 2) {
            visited++;
            bool any = false;
            for (int k = 0; k < 4; k++) {
                int x = qx + (k & 1), y = qy + (k >> 1);
                bool inside = true;
                for (int i = 0; i < 3; i++) inside &= (e[i] + ex[i] * x + ey[i] * y) >= 0;
                if (!inside) continue;
                any = true;
                pixels_inside++;
                uint16_t d = uint16_t((z + r.dzdx() * uint32_t(x) + r.dzdy() * uint32_t(y)) >> 16);
                // Nearer wins; of two at the same depth, the one that came first.
                if (d < depth[k][place(x, y)]) {
                    depth[k][place(x, y)] = d;
                    tag[k][place(x, y)] = number;
                    pixels_won++;
                }
            }
            quads_hit += any;
        }
    }
    quads += visited;
    return visited;
}

int Shade::tile(const std::vector<Record>& pb, const Hsr& hsr, int tx, int ty, uint16_t background,
                std::vector<uint16_t>& frame) {
    // A triangle's colour planes with their start moved to the tile's corner.
    struct Moved {
        uint32_t start[3], dx[3], dy[3];
    };
    auto move = [&](const Record& r) {
        Moved m;
        for (int i = 0; i < 3; i++) {
            m.dx[i] = r.g[3 * i + 1];
            m.dy[i] = r.g[3 * i + 2];
            m.start[i] = r.g[3 * i] + m.dx[i] * uint32_t(TILE * tx) + m.dy[i] * uint32_t(TILE * ty);
        }
        return m;
    };
    auto colour = [](const Moved& m, int x, int y) {
        int c[3];
        for (int i = 0; i < 3; i++) c[i] = Record::channel(m.start[i] + m.dx[i] * uint32_t(x) + m.dy[i] * uint32_t(y));
        return uint16_t((c[0] >> 3) << 11 | (c[1] >> 2) << 5 | (c[2] >> 3));
    };

    // Way B draws the picture; its stores are only counted (a record is the
    // same wherever it is kept).
    std::array<std::vector<uint16_t>, STORES> store;   // most lately used last
    std::set<uint16_t> showing;
    for (int y = 0; y < TILE; y++) {
        for (int x = 0; x < TILE; x++) {
            uint16_t t = hsr.tag_at(x, y);
            uint16_t c = background;
            if (t != TAG_NONE) {
                c = colour(move(pb[t]), x, y);
                showing.insert(t);
                for (int k = 0; k < STORES; k++) {
                    auto& st = store[k];
                    auto at = std::find(st.begin(), st.end(), t);
                    if (at == st.end()) {
                        b_fetches[k]++;
                        if (int(st.size()) == STORE_SIZE[k]) st.erase(st.begin());
                    } else {
                        st.erase(at);
                    }
                    st.push_back(t);
                }
            }
            frame[(ty * TILE + y) * SCREEN_W + tx * TILE + x] = c;
        }
    }

    // Way A, counted: the bounding box's part in the tile, for each
    // triangle that shows.
    for (uint16_t t : showing) {
        const Record& r = pb[t];
        int w = std::min(r.xmax(), TILE * tx + TILE - 1) - std::max(r.xmin(), TILE * tx) + 1;
        int h = std::min(r.ymax(), TILE * ty + TILE - 1) - std::max(r.ymin(), TILE * ty) + 1;
        a_fetches++;
        a_pixels += uint64_t(w * h);
    }
    return int(showing.size());
}

Frame render(const std::vector<Record>& pb, uint16_t background, Stats* stats) {
    Frame frame(SCREEN_W * SCREEN_H);
    Binner binner;
    Lists lists = binner.run(pb);
    Hsr hsr{};
    Shade shade;
    Stats local;
    Stats& s = stats ? *stats : local;
    s.triangles = int(pb.size());

    for (int ty = 0; ty < TILES_Y; ty++) {
        for (int tx = 0; tx < TILES_X; tx++) {
            int tile = ty * TILES_X + tx;
            const auto& list = lists.opaque[tile];

            // Pass 2A
            hsr.clear();
            int clocks = CLEAR_CLOCKS;
            for (uint16_t n : list) clocks += FETCH_CLOCKS + SETUP_CLOCKS + hsr.triangle(pb[n], n, tx, ty);
            for (int k = 0; k < 3; k++) {
                int before = -1;   // the display has had the memory since the last tile
                for (uint16_t n : list) {
                    s.hsr_row_changes[k] += (n >> (3 + k)) != before;
                    before = n >> (3 + k);
                }
            }
            s.list_length[tile] = int(list.size());
            s.hsr_clocks[tile] = clocks;

            // Pass 2B
            int showing = shade.tile(pb, hsr, tx, ty, background, frame);
            std::set<uint16_t> seen;
            for (int y = 0; y < TILE; y++)
                for (int x = 0; x < TILE; x++)
                    if (hsr.tag_at(x, y) == TAG_NONE) s.pixels_background++;
                    else seen.insert(hsr.tag_at(x, y));
            (void)showing;
            s.visible[tile] = int(seen.size());
            s.visible_entries += seen.size();
            for (int k = 0; k < 3; k++) {
                int before = -1;
                for (uint16_t n : seen) {   // in rising order
                    s.shade_row_changes[k] += (n >> (3 + k)) != before;
                    before = n >> (3 + k);
                }
            }
        }
    }
    s.binner = binner;
    s.hsr = hsr;
    s.shade = shade;
    return frame;
}

Frame immediate(const std::vector<Record>& pb, uint16_t background) {
    Frame frame(SCREEN_W * SCREEN_H, background);
    std::vector<uint16_t> depth(SCREEN_W * SCREEN_H, DEPTH_FAR);
    for (const Record& r : pb) {
        if (r.translucent()) continue;
        for (int y = r.ymin(); y <= r.ymax(); y++) {
            for (int x = r.xmin(); x <= r.xmax(); x++) {
                bool inside = true;
                for (int i = 0; i < 3; i++)
                    inside &= int64_t(r.e0(i)) + int64_t(16 * r.a(i)) * x + int64_t(16 * r.b(i)) * y >= 0;
                if (!inside) continue;
                uint16_t d = uint16_t((r.z0() + r.dzdx() * uint32_t(x) + r.dzdy() * uint32_t(y)) >> 16);
                if (d < depth[y * SCREEN_W + x]) {
                    depth[y * SCREEN_W + x] = d;
                    frame[y * SCREEN_W + x] = r.colour(uint32_t(x), uint32_t(y));
                }
            }
        }
    }
    return frame;
}

}  // namespace pvr
