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
    for (auto& m : shown) m.fill(DEPTH_FAR);
    for (auto& m : tag) m.fill(TAG_NONE);
    farthest.fill(DEPTH_FAR);
    cut_outs = false;
}

int Hsr::triangle(const Record& r, uint16_t number, int tx, int ty, std::vector<Fragment>* fragments) {
    triangles++;
    words_read += 2 * HSR_FIELDS;

    // The edge functions and the depth at the tile's first pixel. The tile's
    // vertex is at (32 tx, 32 ty), so each is its value at pixel (0, 0) plus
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

    // The walk goes by blocks of 8 x 8 pixels, and leaves a block out if the
    // triangle has no pixel in it or cannot win one (docs/design.md, "The walk by blocks").
    // What that takes is worked out once a triangle: how far each edge
    // function and the depth are, from a block's first pixel, at the corner
    // pixel where they are largest and where they are smallest.
    constexpr int B = 8, LAST = B - 1;
    int32_t e_most[3], e_least[3];
    for (int i = 0; i < 3; i++) {
        e_most[i] = (ex[i] > 0 ? LAST * ex[i] : 0) + (ey[i] > 0 ? LAST * ey[i] : 0);
        e_least[i] = (ex[i] < 0 ? LAST * ex[i] : 0) + (ey[i] < 0 ? LAST * ey[i] : 0);
    }
    int32_t zx = int32_t(r.dzdx()), zy = int32_t(r.dzdy());
    uint32_t z_least = uint32_t(zx < 0 ? LAST * zx : 0) + uint32_t(zy < 0 ? LAST * zy : 0);   // to the nearest corner
    uint64_t z_span = uint64_t(LAST) * uint64_t(std::abs(int64_t(zx))) + uint64_t(LAST) * uint64_t(std::abs(int64_t(zy)));

    // What a cut-out hides is not known here: its depths stay out of the memories, and what may be meant for its
    // pixels goes on. (The triangle's own pixels are all at different places.)
    bool writes = !r.no_write() && !(fragments && r.cut_out());
    bool nearer_too = fragments && cut_outs && r.depth_func() == DEPTH_EQUAL;

    int visited = 0;
    for (int top = y0 & ~LAST; top <= y1; top += B) {
        for (int left = x0 & ~LAST; left <= x1; left += B) {
            if (!by_blocks && (top != (y0 & ~LAST) || left != (x0 & ~LAST))) continue;   // the old walk: the box at once
            int qx0 = std::max(x0, left), qx1 = std::min(x1, left + LAST), qy0 = std::max(y0, top), qy1 = std::min(y1, top + LAST);
            if (!by_blocks) qx0 = x0, qx1 = x1, qy0 = y0, qy1 = y1;
            uint16_t& word = farthest[size_t((top / B) * (TILE / B) + left / B)];

            if (by_blocks) {
                blocks++;
                // Outside: one edge function is negative at the corner where it is largest.
                // Covered: all are non-negative where they are smallest.
                bool outside = false, covered = true;
                for (int i = 0; i < 3; i++) {
                    int32_t here = e[i] + ex[i] * left + ey[i] * top;
                    outside |= here + e_most[i] < 0;
                    covered &= here + e_least[i] >= 0;
                }
                if (outside) continue;
                // The depth at the block's nearest corner pixel, and at its farthest. They say what the
                // pixels' depths are between only if the 32 bits do not wrap on the way from one to the
                // other (a triangle thinner than a pixel has steps of any size).
                uint32_t z_near = z + r.dzdx() * uint32_t(left) + r.dzdy() * uint32_t(top) + z_least;
                bool sound = uint64_t(z_near) + z_span <= 0xFFFFFFFFull;
                uint16_t nearest = uint16_t(z_near >> 16), far = uint16_t((uint64_t(z_near) + z_span) >> 16);
                // It cannot win: no pixel of it is nearer than the block's word, or as near where that is enough.
                bool or_equal = r.depth_func() == DEPTH_LEQUAL || r.depth_func() == DEPTH_EQUAL;
                bool hidden = !r.always() && sound && (or_equal ? nearest > word : nearest >= word);
                // The block's word is never below the depth of any of its 64 pixels. A triangle that wins
                // only at equal depth changes no depth: where it loses, a farther one may stay.
                if (!hidden && writes && r.depth_func() != DEPTH_EQUAL) {
                    if (r.always()) word = !sound ? DEPTH_FAR : covered ? far : std::max(word, far);
                    else if (covered && sound) word = std::min(word, far);
                }
                if (hidden) {
                    blocks_hidden++;
                    continue;
                }
            }

            for (int qy = qy0; qy <= qy1; qy += 2) {
                for (int qx = qx0; qx <= qx1; qx += 2) {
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
                        // Nearer wins, and of two at the same depth the one that came first,
                        // unless the triangle's depth function says otherwise.
                        bool won = r.wins(d, depth[k][index(x, y)]);
                        if (won || (nearer_too && d < depth[k][index(x, y)])) {
                            if (won && writes) depth[k][index(x, y)] = d;
                            if (fragments) {
                                fragments->push_back({number, x, y, d, won});
                            } else {
                                shown[k][index(x, y)] = d;
                                tag[k][index(x, y)] = number;
                            }
                            pixels_won++;
                        }
                    }
                    quads_hit += any;
                }
            }
        }
    }
    quads += visited;
    if (fragments) quads_over += visited, cut_outs |= r.cut_out();
    return visited;
}

namespace {

// The texels one of a pixel's textures needs, for the cache: a level after the other, each in the order of the
// addresses' lowest two bits, each once.
struct Needed {
    uint32_t addr[8];
    int count = 0;
    bool two = false;      // from two MIP levels
    void add(const Around& a) {
        for (uint32_t low = 0; low < 4; low++) {
            for (int i = 0; i < a.count; i++) {
                bool again = false;
                for (int j = 0; j < i; j++) again |= a.addr[j] == a.addr[i];
                if ((a.addr[i] & 3) == low && !again) addr[count++] = a.addr[i];
            }
        }
    }
};

// The first texture of a record at S, T, Q.
Rgba sample(const Record& r, uint32_t s, uint32_t t, uint32_t q, const World& world, Needed* needed) {
    Texture tex{r.tex_base(), r.tex_nu(), r.tex_nv(), r.tex_levels(), r.wrap_u(), r.wrap_v(), r.tex_format()};
    TexCoord p = perspective(s, t, q);
    uint32_t far = r.mip() ? q : 1u << 31;           // Q for the pixel's LOD: with a fixed level 1/w has no say
    auto look = [&](int level) {
        if (needed) needed->add(texels_around(tex, r.filtered(), p.u, p.v, level));
        return texel(tex, r.filtered(), p.u, p.v, level, [&](uint32_t addr) { return world.read(addr); });
    };
    if (!tex.levels) return look(0);
    if (!r.trilinear()) return look(mip_level(far, r.lod_base(), tex.last_level()));
    Levels l = mip_levels(far, r.lod_base(), tex.last_level());
    Rgba own = look(l.own);
    if (!l.frac) return own;     // (at the last level, nearer than the first, or exactly on one)
    if (needed) needed->two = true;
    Rgba next = look(l.next);
    return {{own.r + (((next.r - own.r) * l.frac) >> 4), own.g + (((next.g - own.g) * l.frac) >> 4),
             own.b + (((next.b - own.b) * l.frac) >> 4)}, own.a + (((next.a - own.a) * l.frac) >> 4)};
}

}  // namespace

Rgba shade_colour(const Record& r, const uint32_t value[Record::PLANES], int depth, bool translucent, const World& world,
                 std::vector<TexCache>* caches) {
    auto channel = [&](int i, bool persp) { return persp ? perspective_channel(value[i], value[5]) : Record::channel(value[i]); };
    Rgb c = {channel(0, r.persp_color()), channel(1, r.persp_color()), channel(2, r.persp_color())};
    const int vertices = channel(8, r.persp_alpha());
    int alpha = r.alpha_of(0, vertices, 255);
    Needed first, second;
    Rgba t1{}, t2{};
    if (r.textured()) {
        t1 = sample(r, value[3], value[4], value[5], world, caches ? &first : nullptr);
        alpha = r.alpha_of(0, vertices, t1.a);
    }
    if (r.has_second()) t2 = sample(r.second(), value[6], value[7], value[5], world, caches ? &second : nullptr);
    auto second_over = [&](Rgb d) { return r.has_second() ? over(r.second_blend(), r.alpha_of(1, vertices, t2.a), t2, d) : d; };
    if (!r.textured()) c = second_over(c);
    else if (r.color_last()) c = combine(r.combine(), {second_over(t1), t1.a}, c);
    else c = second_over(combine(r.combine(), t1, c));
    if (caches) {
        // A lookup is of two levels: one of each texture, or, if either of them needs two, the first texture's and in a lookup
        // of its own the second's.
        if (!first.two && !second.two) {
            for (int i = 0; i < second.count; i++) first.addr[first.count++] = second.addr[i];
            second.count = 0;
        }
        for (TexCache& cache : *caches)
            for (const Needed* n : {&first, &second})
                if (n->count) cache.use(n->addr, n->count);
    }
    if (r.fog()) {
        int w = fog_weight(world.fog, depth);
        // What is added or multiplied fades to what changes nothing: the fog itself is on the pixel below already.
        int blend = translucent ? r.blend() : BLEND_REPLACE;
        Rgb f = blend == BLEND_ADD ? Rgb{0, 0, 0} : blend == BLEND_MODULATE ? Rgb{255, 255, 255}
                : blend == BLEND_MODULATE2 || blend == BLEND_SIGNED ? Rgb{128, 128, 128} : expand565(world.fog_colour);
        c = {c.r + (((f.r - c.r) * w) >> 8), c.g + (((f.g - c.g) * w) >> 8), c.b + (((f.b - c.b) * w) >> 8)};
    }
    return {c, alpha};
}

uint16_t shade_pixel(const Record& r, const uint32_t value[Record::PLANES], int depth, int x, int y, const World& world,
                     std::vector<TexCache>* caches) {
    return to565(shade_colour(r, value, depth, false, world, caches), x, y, r.dither());
}

Shade::Shade() {
    // The RTL's: 512 blocks of 64 words, two in a set. To compare: one in a set, and blocks of 16 (the
    // handoff's), each with 32 and 64 KiB of memory.
    caches = {TexCache(64, 256, 2), TexCache(64, 256), TexCache(64, 512), TexCache(16, 1024), TexCache(16, 2048)};
}

int Shade::tile(const std::vector<Record>& pb, const Hsr& hsr, const std::vector<Fragment>& over_it, int tx, int ty,
                const World& world, std::vector<uint16_t>& frame) {
    // A triangle's planes with their start moved to the tile's origin.
    struct Moved {
        uint32_t start[Record::PLANES], dx[Record::PLANES], dy[Record::PLANES];
    };
    auto move = [&](const Record& r) {
        Moved m;
        for (int i = 0; i < Record::PLANES; i++) {
            const uint32_t* p = &r.shade[size_t(Record::plane_at(i))];
            m.dx[i] = p[1];
            m.dy[i] = p[2];
            m.start[i] = p[0] + m.dx[i] * uint32_t(TILE * tx) + m.dy[i] * uint32_t(TILE * ty);
        }
        return m;
    };
    auto colour = [&](const Record& r, const Moved& m, int x, int y, int depth, bool translucent) {
        uint32_t value[Record::PLANES];
        for (int i = 0; i < Record::PLANES; i++) value[i] = m.start[i] + m.dx[i] * uint32_t(x) + m.dy[i] * uint32_t(y);
        textured_pixels += r.textured() || r.has_second();
        return shade_colour(r, value, depth, translucent, world, &caches);
    };
    auto fetch = [&](uint16_t t) {
        if (std::find(hw_kept.begin(), hw_kept.end(), t) != hw_kept.end()) return;
        hw_fetches++;
        hw_log.push_back(t);
        if (hw_kept.size() == 16) hw_kept.erase(hw_kept.begin());
        hw_kept.push_back(t);
    };
    struct Kept {
        Rgb c;
        bool dither;
    };
    std::array<Kept, TILE * TILE> kept;

    // Way B draws the image; its record caches are only counted (a record is the
    // same wherever it is kept).
    std::array<std::vector<uint16_t>, RECORD_CACHES> cache;   // most lately used last
    std::set<uint16_t> visible;
    for (int y = 0; y < TILE; y++) {
        for (int x = 0; x < TILE; x++) {
            uint16_t t = hsr.tag_at(x, y);
            Kept& c = kept[size_t(y * TILE + x)];
            c = {expand565(world.background), false};
            if (t != TAG_NONE) {
                c = {colour(pb[t], move(pb[t]), x, y, hsr.depth_at(x, y), false), pb[t].dither()};
                visible.insert(t);
                fetch(t);
                for (int k = 0; k < RECORD_CACHES; k++) {
                    auto& st = cache[k];
                    auto at = std::find(st.begin(), st.end(), t);
                    if (at == st.end()) {
                        b_fetches[k]++;
                        if (int(st.size()) == RECORD_CACHE_SIZE[k]) st.erase(st.begin());
                    } else {
                        st.erase(at);
                    }
                    st.push_back(t);
                }
            }
        }
    }
    std::array<int, TILE * TILE> written;     // the depth last written by a translucent pixel; -1: none has
    written.fill(-1);
    struct Write {
        size_t n;       // the pixel's place in the order
        uint16_t depth;
    };
    std::array<std::vector<Write>, TILE * TILE> landed;     // the same, all of them
    bool farther = false;                     // a triangle that may write a farther depth has been: no more is left out
    for (size_t n = 0; n < over_it.size(); n++) {
        const Fragment& f = over_it[n];
        const Record& r = pb[f.number];
        const auto& writes = landed[size_t(f.y * TILE + f.x)];
        farther |= r.sends_farther();
        fragments_behind += !farther && !writes.empty() && r.hidden_behind(f.depth, writes.back().depth);
        int before = look ? look(ty * TILES_X + tx, n) : LOOK_NO;
        bool skip = before == LOOK_SKIP;
        if (before >= 0 && !farther)
            for (size_t i = writes.size(); i-- > 0;)
                if (writes[i].n + size_t(before) < n) {
                    skip = r.hidden_behind(f.depth, writes[i].depth);
                    break;
                }
        if (skip) {
            int last = written[size_t(f.y * TILE + f.x)];
            fragments_skipped++;
            skipped_wrong += last < 0 ? f.won : r.wins(f.depth, uint16_t(last));
            continue;
        }
        Kept& c = kept[size_t(f.y * TILE + f.x)];
        fetch(f.number);
        fragments++;
        Rgba s = colour(r, move(r), f.x, f.y, f.depth, true);
        int& last = written[size_t(f.y * TILE + f.x)];
        if (r.cut_out() && s.a < r.alpha_ref()) {
            fragments_clear++;
        } else if (last < 0 ? !f.won : !r.wins(f.depth, uint16_t(last))) {
            fragments_hidden++;
        } else {
            c = {over(r.blend(), s.a, s, c.c), r.dither()};
            if (!r.no_write()) last = f.depth, landed[size_t(f.y * TILE + f.x)].push_back({n, f.depth});
        }
    }
    for (int y = 0; y < TILE; y++)
        for (int x = 0; x < TILE; x++) {
            const Kept& c = kept[size_t(y * TILE + x)];
            frame[size_t((ty * TILE + y) * SCREEN_W + tx * TILE + x)] = to565(c.c, tx * TILE + x, ty * TILE + y, c.dither);
        }

    // Way A, counted: the bounding box's part in the tile, for each
    // triangle that is visible.
    for (uint16_t t : visible) {
        const Record& r = pb[t];
        int w = std::min(r.xmax(), TILE * tx + TILE - 1) - std::max(r.xmin(), TILE * tx) + 1;
        int h = std::min(r.ymax(), TILE * ty + TILE - 1) - std::max(r.ymin(), TILE * ty) + 1;
        a_fetches++;
        a_pixels += uint64_t(w * h);
    }
    return int(visible.size());
}

namespace {

// The passes over these tiles, in this order; the rest of the frame is left as it is.
void render_tiles(const std::vector<Record>& pb, const World& world, Stats* stats, const std::vector<int>& tiles, Frame& frame,
                  const Lists* given = nullptr) {
    Binner binner;
    Lists lists = given ? *given : binner.run(pb);
    Hsr hsr{};
    hsr.by_blocks = !(stats && stats->old_walk);
    Shade shade;
    Stats local;
    Stats& s = stats ? *stats : local;
    shade.look = s.shade.look;
    s.triangles = int(pb.size());

    for (int tile : tiles) {
        const int tx = tile % TILES_X, ty = tile / TILES_X;
        const auto& list = lists.opaque[tile];

        // Pass 2A
        hsr.clear();
        int clocks = CLEAR_CLOCKS;
        for (uint16_t n : list) clocks += FETCH_CLOCKS + SETUP_CLOCKS + hsr.triangle(pb[n], n, tx, ty);
        if (s.study) s.walk.tile(pb, list, tx, ty);
        for (int k = 0; k < 3; k++) {
            int before = -1;   // the display has had the memory since the last tile
            for (uint16_t n : list) {
                s.hsr_row_changes[k] += (n >> (3 + k)) != before;
                before = n >> (3 + k);
            }
        }
        std::vector<Fragment> fragments;
        for (uint16_t n : lists.translucent[tile])
            clocks += FETCH_CLOCKS + SETUP_CLOCKS + hsr.triangle(pb[n], n, tx, ty, &fragments);
        s.list_length[tile] = int(list.size());
        s.hsr_clocks[tile] = clocks;

        // Pass 2B
        int visible = shade.tile(pb, hsr, fragments, tx, ty, world, frame);
        std::set<uint16_t> seen;
        for (int y = 0; y < TILE; y++)
            for (int x = 0; x < TILE; x++)
                if (hsr.tag_at(x, y) == TAG_NONE) s.pixels_background++;
                else seen.insert(hsr.tag_at(x, y));
        (void)visible;
        s.visible[tile] = int(seen.size());
        s.seen[tile].assign(seen.begin(), seen.end());
        s.visible_entries += seen.size();
        for (int k = 0; k < 3; k++) {
            int before = -1;
            for (uint16_t n : seen) {   // in rising order
                s.shade_row_changes[k] += (n >> (3 + k)) != before;
                before = n >> (3 + k);
            }
        }
    }
    s.binner = binner;
    s.hsr = hsr;
    s.shade = shade;
}

// The first tiles_x x tiles_y tiles, row by row, of a frame that has nothing else.
Frame render_corner(const std::vector<Record>& pb, const World& world, Stats* stats, int tiles_x, int tiles_y, const Lists* lists) {
    std::vector<int> tiles;
    for (int ty = 0; ty < tiles_y; ty++)
        for (int tx = 0; tx < tiles_x; tx++) tiles.push_back(ty * TILES_X + tx);
    Frame frame(SCREEN_W * SCREEN_H);
    render_tiles(pb, world, stats, tiles, frame, lists);
    return frame;
}

void into_texture(const Frame& frame, World& world, const Texture& target) {
    int w = 1 << target.nu, h = 1 << target.nv;
    if (world.mem.size() < target.base + size_t(w * h)) world.mem.resize(target.base + size_t(w * h));
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            world.mem[target.base + morton_offset(std::min(target.nu, target.nv), uint32_t(x), uint32_t(y))] = frame[size_t(y * SCREEN_W + x)];
}

Frame immediate_frame(const std::vector<Record>& pb, const World& world);

}  // namespace

void draw_into(const std::vector<Record>& pb, World& world, const Texture& target, Stats* stats, const Lists* lists) {
    int w = 1 << target.nu, h = 1 << target.nv;
    into_texture(render_corner(pb, world, stats, (w + TILE - 1) / TILE, (h + TILE - 1) / TILE, lists), world, target);
}

Frame render(const std::vector<Record>& pb, const World& world, Stats* stats, const Lists* lists) {
    if (world.before.empty()) return render_corner(pb, world, stats, TILES_X, TILES_Y, lists);
    World w = world;
    for (const Pass& pass : world.before) draw_into(pass.records, w, pass.target, nullptr);
    return render_corner(pb, w, stats, TILES_X, TILES_Y, lists);
}

void render_run(const std::vector<Record>& pb, const World& world, const TileRun& run, Frame& frame, Stats* stats, const Lists& lists) {
    std::vector<int> tiles;
    for (int at = run.begin(); at < run.end(); at++) tiles.push_back(TileRun::tile_at(at, run.columns));
    render_tiles(pb, world, stats, tiles, frame, &lists);
}

Frame immediate(const std::vector<Record>& pb, const World& world) {
    if (world.before.empty()) return immediate_frame(pb, world);
    World w = world;
    for (const Pass& pass : world.before) into_texture(immediate_frame(pass.records, w), w, pass.target);
    return immediate_frame(pb, w);
}

namespace {

Frame immediate_frame(const std::vector<Record>& pb, const World& world) {
    struct Kept {
        Rgb c;
        bool dither;
    };
    std::vector<Kept> kept(SCREEN_W * SCREEN_H, Kept{expand565(world.background), false});
    std::vector<uint16_t> depth(SCREEN_W * SCREEN_H, DEPTH_FAR);
    // Everything opaque, then everything translucent, each in the order given.
    for (bool translucent : {false, true}) {
        for (const Record& r : pb) {
            if (r.translucent() != translucent) continue;
            for (int y = r.ymin(); y <= r.ymax(); y++) {
                for (int x = r.xmin(); x <= r.xmax(); x++) {
                    bool inside = true;
                    for (int i = 0; i < 3; i++)
                        inside &= int64_t(r.e0(i)) + int64_t(16 * r.a(i)) * x + int64_t(16 * r.b(i)) * y >= 0;
                    if (!inside) continue;
                    uint16_t d = uint16_t((r.z0() + r.dzdx() * uint32_t(x) + r.dzdy() * uint32_t(y)) >> 16);
                    if (r.wins(d, depth[y * SCREEN_W + x])) {
                        uint32_t value[Record::PLANES];
                        for (int i = 0; i < Record::PLANES; i++) {
                            const uint32_t* p = &r.shade[size_t(Record::plane_at(i))];
                            value[i] = p[0] + p[1] * uint32_t(x) + p[2] * uint32_t(y);
                        }
                        Kept& c = kept[size_t(y * SCREEN_W + x)];
                        Rgba s = shade_colour(r, value, d, translucent, world);
                        if (translucent && r.cut_out() && s.a < r.alpha_ref()) continue;   // it is not there at all
                        if (!r.no_write()) depth[y * SCREEN_W + x] = d;
                        c = {translucent ? over(r.blend(), s.a, s, c.c) : s, r.dither()};
                    }
                }
            }
        }
    }
    Frame frame(SCREEN_W * SCREEN_H);
    for (int y = 0; y < SCREEN_H; y++)
        for (int x = 0; x < SCREEN_W; x++) {
            const Kept& c = kept[size_t(y * SCREEN_W + x)];
            frame[size_t(y * SCREEN_W + x)] = to565(c.c, x, y, c.dither);
        }
    return frame;
}

}  // namespace

}  // namespace pvr
