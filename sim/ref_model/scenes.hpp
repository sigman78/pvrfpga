// Test scenes: parameter buffers made up here, so that the studies and the
// tests need no files.
#pragma once
#include <string>
#include <vector>

#include "format.hpp"

namespace pvr {

struct Scene {
    std::string name, what;
    std::vector<Record> (*make)(unsigned seed);
};

const std::vector<Scene>& scenes();
const Scene* find_scene(const std::string& name);

}  // namespace pvr
