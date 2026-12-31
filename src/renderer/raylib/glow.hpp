#pragma once

#include "../scene.hpp"

// Lets explosions be brighter than white. While any are going on, the 3D scene is drawn
// into a floating point target, whatever is over full brightness bleeds light around
// itself, and blast waves bend the picture. Colours up to white come out as they went in
// (to within a few steps of 255), and with no explosions none of this runs.

namespace renderer {

class Glow {
public:
    void Init();
    void Shutdown();

    // Sends drawing to the bright target. Call with the window bound, before BeginMode3D.
    void Begin();

    /**
     * @brief puts the finished picture on the window
     * @param f the explosions, for their flash and blast waves
     * @param cam camera the scene was drawn with
     */
    void End(const ExplosionFrame& f, const RCamera& cam);

    bool On() const { return on_; }

private:
    static constexpr int kLevels = 6;
    struct Target { unsigned fbo = 0, tex = 0; int w = 0, h = 0; };

    void resize(int w, int h);
    void release();
    void pass(const Target& to, unsigned program, unsigned tex);

    bool     on_ = false;
    int      w_ = 0, h_ = 0;
    unsigned window_ = 0;                      // framebuffer to come back to
    unsigned fbo_ = 0, color_ = 0, depth_ = 0; // multisampled scene
    Target   scene_;
    Target   down_[kLevels], up_[kLevels];
    unsigned vao_ = 0;
    unsigned bright_ = 0, shrink_ = 0, grow_ = 0, final_ = 0;
};

}
