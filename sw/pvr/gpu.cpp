#include "gpu.hpp"

#include <algorithm>
#include <memory>
#include <string>

namespace pvr::gpu {

namespace {

double dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 cross(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
double mix(double a, double b, double t) { return a + (b - a) * t; }
Vec3 mix(Vec3 a, Vec3 b, double t) { return {mix(a.x, b.x, t), mix(a.y, b.y, t), mix(a.z, b.z, t)}; }
Vertex mix(const Vertex& a, const Vertex& b, double t) {
    return {mix(a.p, b.p, t), mix(a.colour, b.colour, t), mix(a.alpha, b.alpha, t), mix(a.u, b.u, t), mix(a.v, b.v, t), mix(a.u2, b.u2, t), mix(a.v2, b.v2, t)};
}

// The part of the polygon where `inside` of a corner's place is not negative.
template <class F> void cut(std::vector<Vertex>& polygon, std::vector<Vertex>& kept, F inside) {
    kept.clear();
    for (size_t i = 0; i < polygon.size(); i++) {
        const Vertex &a = polygon[i], &b = polygon[(i + 1) % polygon.size()];
        const double da = inside(a.p), db = inside(b.p);
        if (da >= 0) kept.push_back(a);
        if ((da >= 0) != (db >= 0)) kept.push_back(mix(a, b, da / (da - db)));
    }
    polygon.swap(kept);
}

// Both of a pair are looked up alike, so that one of them alone gives the texels it gave in the pair.
bool alike(const Material& a, const Material& b) {
    return a.filter == b.filter && a.mip == b.mip && a.trilinear == b.trilinear && a.mip_bias == b.mip_bias && a.level == b.level &&
           a.wrap_u == b.wrap_u && a.wrap_v == b.wrap_v && a.tex.levels == b.tex.levels;
}

}  // namespace

void CommandList::draw_indexed(std::span<const Vertex> vertices, std::span<const uint16_t> indices, int corners) {
    if (state_.pipeline == Pipeline{}) throw std::logic_error("a draw before set_pipeline()");
    if (cameras_.empty()) throw std::logic_error("a draw before set_camera()");
    if (corners < 3 || indices.size() % size_t(corners)) throw std::invalid_argument("the indices are not whole polygons");
    for (uint16_t i : indices)
        if (i >= vertices.size()) throw std::out_of_range("an index beyond the vertices");
    if (indices.empty()) return;
    draws_.push_back({state_, cameras_.size(), models_.size(), vertices_.size(), vertices.size(), indices_.size(), indices.size(), corners});
    vertices_.insert(vertices_.end(), vertices.begin(), vertices.end());
    indices_.insert(indices_.end(), indices.begin(), indices.end());
}

Texture Device::create_texture(int nu, int nv, bool levels, std::span<const uint16_t> texels, int format) {
    if (nu < 0 || nv < 0 || nu > 10 || nv > 10 || texels.size() != size_t(1) << (nu + nv)) throw std::invalid_argument("a texture's size");
    return add_texture(world_, nu, nv, levels, texels, format);
}

Pipeline Device::create_pipeline(const PipelineDesc& desc) {
    State s{desc, desc.material, desc.material, false};
    const Material& m = desc.material;
    // The second texture over the first by the vertex alpha, the colour last: at 0 it is not seen, at 255 the first is not.
    if (m.texture && m.second && m.second->blend == BLEND_ALPHA && m.second->no_tex_alpha && !m.second->no_vtx_alpha && m.second->alpha == 255 &&
        m.second->scale == 0 && m.second->pair == 1 && m.color_last && !desc.translucent && alike(m, *m.second)) {
        s.may_drop = true;
        s.first_only.second = nullptr;
        s.second_only.tex = m.second->tex, s.second_only.second = nullptr;
    }
    pipelines_.push_back(std::move(s));
    return {uint32_t(pipelines_.size() - 1)};
}

void Device::draw(const CommandList& list, const CommandList::Draw& d) {
    if (d.state.pipeline.number >= pipelines_.size()) throw std::out_of_range("a pipeline that this device did not make");
    const State& state = pipelines_[d.state.pipeline.number];
    const Camera& camera = list.cameras_[d.camera - 1];
    const Model model = d.model ? list.models_[d.model - 1] : Model{};
    stats_.draws++, stats_.vertices += d.vertices;

    // Each vertex once, whatever number of polygons name it: from the eye, x to the right, y up, z ahead.
    std::vector<Vertex> seen(list.vertices_.begin() + long(d.first_vertex), list.vertices_.begin() + long(d.first_vertex + d.vertices));
    for (Vertex& v : seen) {
        const Vec3 o = v.p, &a = model.x, &b = model.y, &c = model.z;
        const Vec3 p{a.x * o.x + b.x * o.y + c.x * o.z + model.at.x - camera.eye.x, a.y * o.x + b.y * o.y + c.y * o.z + model.at.y - camera.eye.y,
                     a.z * o.x + b.z * o.y + c.z * o.z + model.at.z - camera.eye.z};
        v.p = {dot(p, camera.right), dot(p, camera.up), dot(p, camera.ahead)};
        v.colour = {v.colour.x * d.state.tint, v.colour.y * d.state.tint, v.colour.z * d.state.tint};
    }

    const double wide = SCREEN_W / 2 / camera.focal, tall = SCREEN_H / 2 / camera.focal;
    std::vector<Vertex> polygon, spare;
    std::vector<pvr::Vertex> flat;
    for (size_t at = d.first_index; at < d.first_index + d.indices; at += size_t(d.corners)) {
        stats_.polygons++;
        polygon.clear();
        for (int k = 0; k < d.corners; k++) polygon.push_back(seen[list.indices_[at + size_t(k)]]);
        if (state.desc.cull != Cull::none) {
            const double turn = dot(polygon[0].p, cross(polygon[1].p, polygon[2].p));      // above 0: counterclockwise as the eye sees it
            if (state.desc.cull == Cull::back ? turn <= 0 : turn >= 0) {
                stats_.culled++;
                continue;
            }
        }
        cut(polygon, spare, [&](Vec3 e) { return e.z - camera.near; });
        cut(polygon, spare, [&](Vec3 e) { return e.z * wide - e.x; }), cut(polygon, spare, [&](Vec3 e) { return e.z * wide + e.x; });
        cut(polygon, spare, [&](Vec3 e) { return e.z * tall - e.y; }), cut(polygon, spare, [&](Vec3 e) { return e.z * tall + e.y; });
        if (polygon.size() < 3) {
            stats_.culled++;
            continue;
        }
        const Material* material = &state.desc.material;
        if (state.may_drop) {      // one texture's time instead of two
            if (std::all_of(polygon.begin(), polygon.end(), [](const Vertex& v) { return v.alpha <= 0; })) material = &state.first_only;
            else if (std::all_of(polygon.begin(), polygon.end(), [](const Vertex& v) { return v.alpha >= 255; })) {
                material = &state.second_only;
                for (Vertex& v : polygon) v.u = v.u2, v.v = v.v2;
            }
            stats_.second_dropped += material != &state.desc.material;
        }
        flat.clear();
        for (const Vertex& v : polygon) {
            pvr::Vertex x;
            x.x = std::clamp(SCREEN_W / 2 + camera.focal * v.p.x / v.p.z, 0.0, double(SCREEN_W));
            x.y = std::clamp(SCREEN_H / 2 - camera.focal * v.p.y / v.p.z, 0.0, double(SCREEN_H));
            x.z = camera.far * (v.p.z - camera.near) / (v.p.z * (camera.far - camera.near));
            x.r = std::clamp(v.colour.x, 0.0, 255.0), x.g = std::clamp(v.colour.y, 0.0, 255.0), x.b = std::clamp(v.colour.z, 0.0, 255.0);
            x.a = std::clamp(v.alpha, 0.0, 255.0);
            x.u = v.u, x.v = v.v, x.u2 = v.u2, x.v2 = v.v2, x.w = v.p.z;
            flat.push_back(x);
        }
        for (size_t i = 1; i + 1 < flat.size(); i++) {
            const std::vector<FixedVertex> fan = to_screen(flat[0], flat[i], flat[i + 1], *material);
            for (size_t k = 1; k + 1 < fan.size(); k++)
                if (has_pixels(fan[0], fan[k], fan[k + 1], *material)) triangles_.push_back({{fan[0], fan[k], fan[k + 1]}, *material, state.desc.translucent});
        }
    }
}

IndexedFrame Device::submit(std::initializer_list<const CommandList*> lists) {
    triangles_.clear(), stats_ = {};
    for (const CommandList* list : lists)
        for (const CommandList::Draw& d : list->draws_) draw(*list, d);
    stats_.triangles = triangles_.size();
    if (triangles_.size() > size_t(MAX_TRIANGLES))
        throw FrameTooLarge("a frame of " + std::to_string(triangles_.size()) + " triangles; the board takes " + std::to_string(MAX_TRIANGLES));
    std::vector<const Source*> sources;
    for (const Source& s : triangles_) sources.push_back(&s);
    IndexedFrame frame = build_indexed(sources);
    if (!frame.fits())
        throw FrameTooLarge("a frame of " + std::to_string(frame.vertices.size()) + " vertices, " + std::to_string(frame.materials.size()) + " materials and " +
                            std::to_string(frame.entries.size()) + " list entries; the board takes " + std::to_string(MAX_VERTICES) + ", " +
                            std::to_string(MAX_MATERIALS) + " and " + std::to_string(MAX_ENTRIES));
    return frame;
}

}  // namespace pvr::gpu
