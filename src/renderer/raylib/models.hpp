#pragma once

#include "../render_backend.hpp"
#include <vector>

// raylib's rocket: a wireframe hull + gimballed bell with its thrust line, an
// exhaust plume of flowing streamlines that widens as the air thins, hot streaks
// when it flies fast through air, and the detonation as shells and fragments.
// Drawn through the backend interface; the backend turns every mesh into its
// outline (see wire.hpp). Separate from bgfx's model so each can evolve alone.

namespace renderer {

class RocketModel {
public:
    // Select (building on first sight) the hull/bell for these dimensions. One
    // RocketModel is shared by every rocket, so each distinct stage config is
    // built once and reused as the draw loop moves between rockets.
    void Ensure(RenderBackend& b, const RocketDims& dims);
    void Draw(RenderBackend& b, const RocketFrame& f) const;

private:
    void drawThrustAxis(RenderBackend& b, const RocketFrame& f) const;
    void drawPlume(RenderBackend& b, const RocketFrame& f) const;
    void drawWake(RenderBackend& b, const RocketFrame& f) const;
    void drawDetonation(RenderBackend& b, const RocketFrame& f) const;

    struct HullBell { RocketDims dims; MeshHandle hull; MeshHandle bell; std::vector<MeshHandle> fins; };
    HullBell buildHullBell(RenderBackend& b, const RocketDims& d) const;

    std::vector<HullBell> cache_;   // one entry per distinct stack dimension set

    RocketDims dims_{};             // dims of the selected hull/bell
    MeshHandle hull_    = 0;        // selected by Ensure, drawn by Draw
    MeshHandle bell_    = 0;
    std::vector<MeshHandle> fins_;  // one fin per section, 0 if it has none
    MeshHandle diamond_ = 0;        // unit octahedron: Mach diamonds
    MeshHandle shell_   = 0;        // unit sphere: explosion shells
};

}
