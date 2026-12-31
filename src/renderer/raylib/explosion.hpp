#pragma once

#include "wire.hpp"
#include "../scene.hpp"
#include <unordered_map>

// Draws the explosions in the display's style. Billows are solid shapes under a wire,
// like the globe, with fire showing through the creases, and as they burn out the skin
// goes first and leaves the wire. Hull pieces are hidden-line outlines that cool from
// white hot. Everything of one kind goes to the GPU in one draw, whichever explosion it
// belongs to. Colours run far over white, see glow.hpp for what becomes of that.

namespace renderer {

class ExplosionModel {
public:
    void Init();       // needs the GL context
    void Shutdown();

    // `sun` is the direction to the sun (view space), null if unknown.
    void Draw(wire::Pipeline& p, const ExplosionFrame& f, const RCamera& cam, int screen_h, const RVec3* sun);

private:
    // A vertex buffer refilled every frame, in turns so the GPU never reads what is being written.
    struct Stream {
        unsigned vbo[3] = {};
        size_t   size[3] = {};
        int      slot = 0;
        void Fill(const void* data, size_t bytes);   // leaves the buffer bound
        void Free();
    };
    struct Ball { unsigned vao = 0, vbo = 0; int count = 0; };   // unit sphere, loose triangles
    struct Shape { std::vector<uint32_t> edges; bool used; };
    struct WreckVertex { RVec3 pos; float heat, alpha; };

    void drawWreck(wire::Pipeline& p, const ExplosionFrame& f, const RCamera& cam, float focal, const RVec3* sun);
    void drawGas(wire::Pipeline& p, const ExplosionFrame& f, const RCamera& cam, float focal, const RVec3* sun);
    void drawShells(wire::Pipeline& p, const ExplosionFrame& f, const RCamera& cam);
    void drawSparks(wire::Pipeline& p, const ExplosionFrame& f);

    static constexpr int kLevels = 5;
    Ball     balls_[kLevels];
    unsigned gas_ = 0, shell_ = 0, sparks_ = 0, wreck_ = 0;   // programs
    unsigned empty_ = 0, wreckVao_ = 0;
    Stream   gasStream_, wreckStream_;

    std::unordered_map<unsigned, Shape> shapes_;   // outlines of the pieces, by id
    // Reused every frame.
    std::vector<LineVertex>  glints_;
    std::vector<WreckVertex> tris_, edges_, corners_;
    std::vector<ExplosionFrame::Gas> sorted_[kLevels];
    std::vector<std::pair<float, uint32_t>> order_;
};

}
