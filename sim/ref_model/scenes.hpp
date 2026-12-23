// Test scenes: parameter buffers made up here, so that the studies and the
// tests need no files.
#pragma once
#include <string>
#include <vector>

#include "format.hpp"
#include "pipeline.hpp"

namespace pvr {

struct Scene {
    std::string name, what;
    // The triangles; textures and the frame's registers go into `world`.
    std::vector<Record> (*make)(unsigned seed, World& world);
    bool demo_only = false;      // to be looked at: not in the model's tests, nor in `all`; only when asked for by name
};

const std::vector<Scene>& scenes();
const Scene* find_scene(const std::string& name);

}  // namespace pvr
