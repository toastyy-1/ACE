#pragma once

#include "wire.hpp"
#include "../scene.hpp"
#include <unordered_map>

// Wreckage and burning gas in the display's style: hull pieces are hidden-line
// outlines that cool from white hot, and the billows are solid shapes under a
// brighter wire, like the globe. The shader makes them boil (see wire.cpp).

namespace renderer {

class ExplosionModel {
public:
    void Init();       // needs the GL context
    void Shutdown();

    // `sun` is the direction to the sun (view space), null if unknown.
    void Draw(wire::Pipeline& p, const ExplosionFrame& f, const RCamera& cam, int screen_h, const RVec3* sun);

private:
    struct Shape { wire::GpuMesh mesh; bool used; };
    std::unordered_map<unsigned, Shape> shapes_;   // the pieces' meshes, by id
    wire::GpuMesh ball_;
    std::vector<LineVertex> glints_;   // reused every frame
};

}
