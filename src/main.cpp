// Copyright 2026 Tyler Wiggins
// SPDX-License-Identifier: Apache-2.0

#include "sim/inc/config.hpp"
#include "sim/inc/sim.hpp"

#ifdef HEADLESS // make headless

/**
 * @brief called after every sim step
 * @param t sim time (s)
 * @param rockets every rocket in the sim
 */
static void headless_output(double t, const std::vector<Rocket>& rockets) {
}

int main(int argc, char** argv) {
    const std::string setup_dir = find_setup(argc > 1 ? argv[1] : "example");
    sim::Sim s(setup_dir);
    s.Run({.on_step = headless_output});
    return 0;
}

#else

#include "renderer/renderer.hpp"
#include "renderer/sim_bridge.hpp"
#ifdef USE_BGFX
#include "renderer/bgfx/bgfx_backend.hpp"
#else
#include "renderer/raylib/raylib_backend.hpp"
#endif

int main(int argc, char** argv) {
    const std::string setup_dir = find_setup(argc > 1 ? argv[1] : "example");
    sim::Sim s(setup_dir);

#ifdef USE_BGFX
    renderer::BgfxBackend backend;   // make bgfx
#else
    renderer::RaylibBackend backend; // make
#endif
    renderer::SimBridge bridge(s);
    renderer::Renderer r(backend, bridge, setup_dir);

    bridge.Start();
    r.Run();
    bridge.Stop();
    return 0;
}

#endif
