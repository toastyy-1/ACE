#pragma once

#include "scene_context.hpp"

// Line work drawn over the scene: launch pads and aim points, axes, and the
// velocity and force arrows.

namespace renderer {

class Overlays {
public:
    void Init(RenderBackend& b);   // uploads the shared marker meshes

    void DrawSites(const Scene& s);
    void DrawEciAxes(const Scene& s);
    void DrawBodyAxes(const Scene& s);
    void DrawForces(const Scene& s);

private:
    void pad(const Scene& s, const RocketSnapshot& r, const FlightRecord& f);

    MeshHandle sphere_ = 0, cone_ = 0;
    std::vector<LineVertex> lines_;   // reused by every draw
};

}
