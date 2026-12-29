// The graphics API: what a program on the PC draws with (docs/graphics-api.md).
//
//   Device gpu;                                                   once: what stays in the board's memory
//   Texture stone = gpu.create_texture(7, 7, true, texels);
//   gpu.set_background(..), gpu.set_fog(..);
//   Pipeline wall = gpu.create_pipeline({.material = .., .translucent = false});
//
//   CommandList list;                                             each frame
//   list.set_camera(camera);
//   list.set_pipeline(wall);
//   list.draw_indexed(vertices, indices);
//   IndexedFrame frame = gpu.submit({&list});                     the frame's words are frame.pack()
//
// The board has no transform and keeps no vertices from one frame to the next: it reads a frame of vertices on the screen, triangles, materials and
// tile lists. submit() makes that frame: transform, clipping, culling, set-up of what is shared, tile lists. So textures, fog and
// background are uploaded once, and all geometry goes over with each frame (about 48 KB for the lagoon's thousand triangles).
#pragma once
#include <array>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <span>
#include <stdexcept>
#include <vector>

#include "indexed.hpp"
#include "pipeline.hpp"
#include "setup.hpp"

namespace pvr::gpu {

struct Vec3 {
    double x = 0, y = 0, z = 0;
};

// A vertex as the program has it: in the world, or in an object that set_model() places there.
struct Vertex {
    Vec3 p;
    Vec3 colour{255, 255, 255};       // 0 .. 255; beyond that it is cut off after clipping
    double alpha = 255;
    double u = 0, v = 0;              // texels of the first texture
    double u2 = 0, v2 = 0;            // texels of the second, if its material has pair = 1
};

struct Camera {
    Vec3 eye, right{1, 0, 0}, up{0, 1, 0}, ahead{0, 0, 1};    // the last three of length 1, each at right angles to the others
    double focal = 430;               // pixels: half the screen's width / tan(half the horizontal angle of view)
    double near = 0.25, far = 220;    // depth is 0 and 1 there. Nothing is clipped at `far`
};

// p to x * p.x + y * p.y + z * p.z + at.
struct Model {
    Vec3 x{1, 0, 0}, y{0, 1, 0}, z{0, 0, 1}, at{0, 0, 0};
};

// The state of the drawing pipeline, all of it, made once and then only named.
enum class Cull { none, back, front };      // a polygon's front is where its corners go round counterclockwise
struct PipelineDesc {
    Material material;                // textures, combine and blend functions, depth, fog, alpha test (setup.hpp)
    Cull cull = Cull::none;
    bool translucent = false;         // drawn after everything that is not, in the order given; blend and alpha test are for these only
};
struct Pipeline {
    uint32_t number = std::numeric_limits<uint32_t>::max();
    auto operator<=>(const Pipeline&) const = default;
};

// What to draw, recorded. It names pipelines and keeps copies of the vertices; it can be submitted again.
class CommandList {
public:
    void set_pipeline(Pipeline pipeline) { state_.pipeline = pipeline; }
    void set_camera(const Camera& camera) { cameras_.push_back(camera); }
    void set_model(const Model& model) { models_.push_back(model); }
    void set_tint(double tint) { state_.tint = tint; }                  // every vertex colour times this
    // Flat convex polygons of `corners` corners each, 3 or more, that name their vertices: a batch. An index counts from the first of `vertices`.
    void draw_indexed(std::span<const Vertex> vertices, std::span<const uint16_t> indices, int corners = 3);
    void clear() { *this = {}; }
    bool empty() const { return draws_.empty(); }

private:
    friend class Device;
    struct State {
        Pipeline pipeline;
        double tint = 1;
    };
    struct Draw {
        State state;
        size_t camera, model;         // one more than the number of the last one set; 0: none was
        size_t first_vertex, vertices, first_index, indices;
        int corners;
    };
    State state_;
    std::vector<Camera> cameras_;
    std::vector<Model> models_;
    std::vector<Vertex> vertices_;
    std::vector<uint16_t> indices_;
    std::vector<Draw> draws_;
};

// More than a frame of the board can hold. What fits is the program's to choose, so nothing is left out in silence.
struct FrameTooLarge : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct FrameStats {
    size_t draws = 0, vertices = 0, polygons = 0;       // as given
    size_t culled = 0;                                  // polygons that look away or are not on the screen
    size_t second_dropped = 0;                          // polygons of two textures of which only one is seen: drawn with that one, for one's time
    size_t triangles = 0;                               // to the board
};

class Device {
public:
    // ---- once: what lies in the board's memory from word 0 on, and its registers ----
    // Texels row by row from the top, (1 << nu) x (1 << nv), words of `format`; the MIP levels are made here.
    Texture create_texture(int nu, int nv, bool levels, std::span<const uint16_t> texels, int format = TEX_565);
    void set_background(uint16_t colour) { world_.background = colour; }
    void set_fog(uint16_t colour, const FogTable& weights) { world_.fog_colour = colour, world_.fog = weights; }
    Pipeline create_pipeline(const PipelineDesc& desc);
    const World& resources() const { return world_; }

    // ---- each frame ----
    // The lists one after the other. Throws FrameTooLarge.
    IndexedFrame submit(std::initializer_list<const CommandList*> lists);
    const FrameStats& stats() const { return stats_; }      // of the last frame
    const std::vector<Source>& triangles() const { return triangles_; }      // of the last frame, for the reference model

private:
    struct State {
        PipelineDesc desc;
        Material first_only, second_only;     // what is left where the vertex alpha hides one of two textures
        bool may_drop = false;
    };
    void draw(const CommandList& list, const CommandList::Draw& draw);

    World world_;
    std::vector<State> pipelines_;
    std::vector<Source> triangles_;
    FrameStats stats_;
};

}  // namespace pvr::gpu
