#pragma once

#include "camera.hpp"
#include "effects.hpp"
#include "explosions.hpp"
#include "flight_log.hpp"
#include "overlays.hpp"
#include "playback.hpp"
#include "render_backend.hpp"
#include "sim_bridge.hpp"
#include "trails.hpp"
#include "trajectory.hpp"
#include <string>
#include <unordered_map>

struct Config;

namespace renderer {

// Runs the display: takes snapshots from the bridge, keeps the pieces below up to
// date, and draws a frame through whichever backend it was given. It never
// touches the sim itself.
class Renderer {
public:
    Renderer(RenderBackend& backend, SimBridge& bridge, const Config& config);
    ~Renderer();

    void Run();   // until the window closes

private:
    void handleInput(double dt);
    CameraTarget target() const;
    void drawFrame(double dt);
    void drawSky(const Scene& s) const;
    void drawEarth(const Scene& s) const;
    void drawRockets(const Scene& s) const;
    void addTarget(const Scene& s, HudFrame& hud) const;

    RenderBackend& backend_;
    SimBridge&     bridge_;

    Playback  playback_;
    FlightLog log_;
    CameraRig camera_;
    Trails    trails_;
    Predictor predictor_;
    Effects   effects_;
    Overlays  overlays_;
    Explosions explosions_;

    std::vector<RocketSnapshot> rockets_;   // this frame, ECEF
    int primary_    = 0;                    // index of the selected rocket
    int primary_id_ = -1;                   // its id, so the selection survives removals

    std::unordered_map<std::string, std::string> target_vehicle_;   // by rocket name, from the config

    // Its own copy, so the sun and moon show even with their gravity off.
    Ephemeris ephem_;
    bool      have_ephem_ = false;

    // Overlay switches, in number key order.
    struct { const char* name; bool on; } toggles_[9] = {
        { "Trajectory", true }, { "Path", true },    { "Labels", true }, { "Pads", true },
        { "Telemetry", true },  { "Debug", false },  { "Effects", true },
        { "Forces", true },     { "Fins", true },
    };
    enum { kTrajectory, kPath, kLabels, kPads, kTelemetry, kDebug, kEffects, kForces, kFins };
};

}
