// The showcase `lagoon`, drawn through the graphics API (gpu.hpp).
#pragma once
#include <memory>

#include "gpu.hpp"

namespace pvr {

class LagoonShow {
public:
    explicit LagoonShow(gpu::Device& gpu);      // textures, fog, background, pipelines: once
    ~LagoonShow();
    IndexedFrame frame(unsigned seed);          // the seed is the frame in 60ths of a second; its thousands leave something out

    static constexpr unsigned FRAMES = 600;     // then it begins again

private:
    struct Kept;
    gpu::Device& gpu_;
    std::unique_ptr<Kept> kept_;
};

}  // namespace pvr
