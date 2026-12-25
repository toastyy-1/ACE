#pragma once

#include "scene_context.hpp"

// Line work drawn over the scene: launch pads and aim points, axes, and the
// velocity and force arrows, and the fin labels.

namespace renderer {

class Overlays {
public:
    void Init(RenderBackend& b);   // uploads the shared marker meshes

    void DrawSites(const Scene& s);
    void DrawEciAxes(const Scene& s);
    void DrawBodyAxes(const Scene& s);
    void DrawForces(const Scene& s);   // the selected rocket's, over everything else
    void DrawFins(const Scene& s);     // labels each moving fin with its number and deflection

private:
    void pad(const Scene& s, const RocketSnapshot& r, const FlightRecord& f);

    MeshHandle sphere_ = 0;
    float      lane_ = 1.0f;          // side of the rocket gravity is drawn on
    std::vector<LineVertex> lines_;   // reused by every draw
};

}
