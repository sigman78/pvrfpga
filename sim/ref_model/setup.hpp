// The host's part: from three vertices to a record (format.hpp). Not hardware.
#pragma once
#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include "format.hpp"
#include "pipeline.hpp"

namespace pvr {

struct FixedVertex {
    int x, y;      // sixteenths of a pixel, 0 .. COORD_MAX
    int z;         // 1 .. 65534
    int r = 255, g = 255, b = 255;   // 0 .. 255
    // For a texture: u / w, v / w and 1 / w, with u and v in texels and w the
    // distance from the eye. These change evenly across the screen.
    double uw = 0, vw = 0, iw = 1;
    double uw2 = 0, vw2 = 0;          // the second pair of coordinates
    int a = 255;                      // vertex alpha, 0 .. 255
};

// What a triangle is drawn with.
struct Material {
    bool texture = false;
    Texture tex;
    bool filter = true;
    bool mip = true;          // mipmapping enabled, if the texture has a mip chain; false: disabled, sampled from `level`
    bool trilinear = true;    // a blend of two of them
    double mip_bias = 0;      // LOD bias, with mipmapping enabled. 1: a level smaller (smoother), -1: a level larger (sharper)
    int level = 0;            // with mipmapping disabled: the fixed level
    int wrap_u = WRAP_REPEAT, wrap_v = WRAP_REPEAT;   // beyond the texture's sides
    bool fog = false;
    bool dither = true;
    int depth_func = DEPTH_LESS;   // DEPTH_ALWAYS: drawn over whatever was given before it
    int depth_bias = 0;       // added to the depth of each vertex: below 0 is nearer (16 bits, signed)
    bool depth_write = true;  // without: what is given after it is tested as if it were not there
    int blend = BLEND_REPLACE;   // of a translucent triangle: how it goes over what is there (pixel.hpp, over())
    int alpha = 255;          // of the same: 0 .. 255, with BLEND_ADD and BLEND_ALPHA; times the vertices' and the texel's
    bool no_tex_alpha = false, no_vtx_alpha = false;   // but not times the texel's, not times the vertices'
    int combine = COMBINE_MODULATE;   // how the texture and the vertex colour are combined (pixel.hpp, combine())
    bool persp_color = false; // vertex colour and vertex alpha in perspective (by the vertices' iw), with a texture or without; else linear on the screen
    bool color_last = false;  // with two textures: these first, then the vertex colour (else the second texture comes last)
    int alpha_ref = 0;        // of the same, with any blend: a pixel whose alpha is below this is not drawn and writes no
                              // depth (0: every pixel is). Not with DEPTH_ALWAYS and depth write together
    // A second texture over the first: this material's texture, filter, MIP and wrap settings, and `blend`, `alpha` and what is
    // left out of that for how it goes over it. `pair` and `scale` say by which coordinates.
    std::shared_ptr<const Material> second;
    int pair = 0;             // of a second one: 0 the vertices' first pair of coordinates, 1 their second
    int scale = 0;            //   times 2^scale: 0 .. 3
    int clip_w = SCREEN_W, clip_h = SCREEN_H;   // the render target, if it is smaller than the screen
};

// A vertex's depth with a material's bias: kept within what a vertex may have.
inline int biased(int z, int bias) { return std::clamp(z + bias, 1, 65534); }

// The record of a triangle, or nothing if it has no area or no pixel's centre
// can be in it. The vertices may come in either winding.
std::optional<Record> setup(FixedVertex c0, FixedVertex c1, FixedVertex c2, bool translucent = false, const Material& material = {});

// Whether setup() makes a record of the triangle.
bool has_pixels(const FixedVertex& c0, const FixedVertex& c1, const FixedVertex& c2, const Material& material = {});

// A vertex before it is clipped to the screen and rounded to sixteenths.
struct Vertex {
    double x, y;   // pixels
    double z;      // 0 .. 1, nearer is smaller
    double r = 255, g = 255, b = 255;   // 0 .. 255
    double u = 0, v = 0;                // texels
    double w = 1;                       // distance from the eye, above 0
    double u2 = 0, v2 = 0;              // a second pair, for a second texture
    double a = 255;                     // vertex alpha, 0 .. 255
};

// Clips the triangle to the screen and rounds: the corners of what is left, a fan of triangles about the first (none: nothing is).
std::vector<FixedVertex> to_screen(Vertex p0, Vertex p1, Vertex p2, const Material& material);

// Clips the triangle to the screen, rounds, and appends the records of what is
// left (0 to 5 triangles) to `out`. Returns how many it appended.
int submit(std::vector<Record>& out, Vertex p0, Vertex p1, Vertex p2, bool translucent = false, const Material& material = {});
// The same with one flat colour for the three vertices.
int submit(std::vector<Record>& out, Vertex p0, Vertex p1, Vertex p2, uint16_t colour, bool translucent = false);

// Puts a texture of (1 << nu) x (1 << nv) texels into the world's memory, at
// the next free multiple of 64 words, with its MIP levels if wanted
// (each texel of a level the mean of those it covers, a colour weighted by its
// alpha). `colour(u, v)` gives a texel as a word of the format.
Texture add_texture(World& world, int nu, int nv, bool levels, uint16_t (*colour)(int u, int v), int format = TEX_565);
// The same from its texels, row by row from the top.
Texture add_texture(World& world, int nu, int nv, bool levels, std::span<const uint16_t> texels, int format = TEX_565);

// What a record was set up from: the three vertices as submit() rounded them
// (in the order given, before set-up turns a triangle of the other winding
// round), and the material. indexed.hpp builds its frame of vertices and
// triangles from these. While a log is named, submit() adds every record it
// makes to it; a record is found again by its own words.
struct Source {
    FixedVertex v[3];
    Material material;
    bool translucent = false;
};
struct SourceLog {
    std::map<std::array<uint32_t, GEOM_RECORD_FIELDS + SHADE_RECORD_FIELDS>, Source> by_record;
    const Source* find(const Record& r) const;
};
void log_sources(SourceLog* log);   // nullptr: no longer
void log_source(const Record& record, const Source& source);   // into the log named, if one is

inline uint16_t rgb565(int r, int g, int b) { return uint16_t(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)); }

}  // namespace pvr
