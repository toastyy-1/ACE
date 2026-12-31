#pragma once

#include "mesh.hpp"
#include "render_types.hpp"
#include "rmath.hpp"
#include "../types.hpp"
#include <optional>
#include <string>
#include <vector>

// Backend-neutral *domain* description of the scene's high-level objects. The
// renderer computes these each frame from the sim (it owns the precision-
// critical ECI->view shift).

namespace renderer {

struct FlightRecord;

// The shape of a stage's fins (metres), all zero if it has none.
struct FinShape {
    double c_r = 0;   // root chord
    double c_t = 0;   // tip chord
    double s = 0;     // span
    double x_t = 0;   // sweep length
    double t = 0;     // thickness
    bool operator==(const FinShape&) const = default;
};

// One stage's outer shape (metres). Cones point forward; a sphere's length is
// its diameter.
struct HullSection {
    enum Kind { Cylinder, Cone, Sphere } kind;
    double radius;
    double length;
    FinShape fins{};
    bool operator==(const HullSection&) const = default;
};

// Static rocket dimensions (metres). Changes at staging; the backend rebuilds
// its meshes when these move.
struct RocketDims {
    double length;
    double cm_dist;
    double radius;
    double engine_dist;
    double nose_length;
    double bell_length;
    std::vector<HullSection> sections;   // active stage first, nosecone excluded
};

// Where one fin is this frame.
struct FinPose {
    int   section;   // its stage in RocketDims::sections
    RMat4 model;     // fin-local (see geom::buildFin) -> view
};

// Everything needed to draw the rocket for one frame. Transforms are already in
// view space (the backend must not redo the ECI->view shift, or float jitter
// returns). The backend owns the actual geometry/materials.
struct RocketFrame {
    RocketDims dims;        // current stack dimensions
    RMat4 hull;            // body-local -> view
    RMat4 bell;            // bell-local (gimballed about the engine pivot) -> view
    std::vector<FinPose> fins;   // every fin on the stack, cant and deflection applied
    bool  has_engine;      // false = stage has no engine
    bool  firing;          // plume visible
    float thrust;          // [0,1] plume intensity
    float flick;           // flame flicker multiplier
    float air;             // [0,1] atmospheric density (1 = sea level, 0 = vacuum)
    float heating;         // [0,1] aerodynamic heating (ablation glow); ascent/reentry
    RVec3 vel_dir;         // unit travel direction, view space (windward = normal . vel_dir)
    RVec3 nozzle;          // bell exit, view space (km)
    RVec3 exhaust_dir;     // unit direction the plume travels, view space

    // Detonation. When `exploded` is set the rocket has blown up and has no hull or
    // plume. A backend without DrawExplosions can animate its own explosion at
    // `center` off `det_time`.
    bool  exploded = false;   // this rocket has exploded
    float det_time  = 0.0f;    // seconds elapsed since detonation began
    RVec3 center{};            // rocket position, view space (km) -- explosion anchor

    bool  debris = false;      // a spent stage: no thrust line or plume
    float time   = 0.0f;       // wall clock (s), for animation
};

// Every explosion going on, ready to draw, in view space (km). See explosions.hpp for
// how they move. Heat runs from 1 (white hot) to 0 (cold smoke or metal).
struct ExplosionFrame {
    // A torn-off part of a rocket. `id` names its mesh, which never changes.
    struct Piece { unsigned id; const Mesh* mesh; RMat4 model; RVec3 center; float size, heat, alpha; };
    // A billow of gas. Its skin rolls away from `inward`, the way to the middle of the fire,
    // and burns through from `burnt` 0 to 1. Goes to the GPU as is.
    struct Gas { RVec3 center; float radius; RVec3 inward; float heat; float seed, roll, burnt, dust; };
    // A thin bubble, seen mostly at its rim: a blast wave, or gas spreading in vacuum.
    struct Shell { RVec3 center; float radius; RVec3 axis; float stretch; float power, heat, seed; bool gas; };
    // Sparks and burning streamers from one burst. The GPU works out where each one is, so
    // these are the burst's starting values (SI, directions in view space).
    struct Sparks {
        RVec3 at, core;                // where it went off and where its middle is now (view km)
        RVec3 v, v_core, kick, fall;   // of the rocket, of the middle now, change in the crash, fallen since
        RVec3 axis;                    // direction its momentum throws it
        float focus, splash;           // [0,1] share thrown along the axis, and square to it
        RVec3 up;
        float height, core_height;     // of `at` and `core` above the ground (m)
        float g, air;                  // m/s^2, density / sea level
        float scatter;                 // extra speed from the crash (m/s)
        float age, life, R, seed;
        int   streamers, sparks, embers;
    };
    struct Light { RVec3 center; float size; float color[3]; };
    struct Wave  { RVec3 center; float radius, power; };

    std::vector<Piece>      pieces;
    std::vector<Gas>        gas;
    std::vector<Shell>      shells;
    std::vector<Sparks>     sparks;
    std::vector<LineVertex> lines;    // flashes
    std::vector<Light>      lights;   // brightest first
    std::vector<Wave>       waves;    // strongest first
    float dim = 1.0f;                 // below 1 while a flash dazzles the camera
    float day = 1.0f;                 // sunlight here, 0 at night
    RVec3 up{ 0, 1, 0 };
};

// One rocket, as the HUD sees it.
struct HudRocket {
    std::string label;       // Greek ID, e.g. "α3"
    RVec3  view_pos;         // position, view space (km), for screen labels
    bool   exploded;
    float  thrust;           // [0,1] plume level
    bool   burning;          // engine lit
    bool   lifted;           // has left the pad (or never sat on one)
};

// The selected rocket against its target vehicle, SI units unless noted.
struct HudTarget {
    std::string label;
    double range = 0;                          // between the hulls
    double closing = 0, drift = 0;             // speed toward it, and sideways
    double along = 0, cross = 0, radial = 0;   // our place in its orbital frame: ahead, right, up
    double miss = 0, t_ca = -1;                // gap at the next closest approach, seconds until then (-1 = none)

    bool   docking = false;                    // the docking values below are set
    double align_deg = 0, align_x_deg = 0, align_y_deg = 0;   // turn needed, toward body +X / +Y
    double offset = 0, offset_x = 0, offset_y = 0;            // shift needed, toward body +X / +Y
    double rate_dps = 0;                       // relative rotation rate

    bool   distant = false;                    // the orbit values below are set
    double phase_deg = 0, dalt = 0, dplane_deg = 0;
};

// Everything the HUD shows, gathered once per frame after the 3D pass. A
// backend that draws its own HUD (RenderBackend::DrawHud) gets this in place
// of the renderer's default panels.
struct HudFrame {
    std::vector<HudRocket> rockets;   // every rocket, in the sim's order
    int primary = -1;                 // selected rocket, -1 when none are live

    // Selected rocket, SI units unless noted.
    double met = 0, mass = 0, fuel = 0;
    double fuel_full = 0;             // propellant when the active stage took over
    int    stage = 0;                 // 1-based
    double mach = 0, q = 0;           // Mach number, dynamic pressure (Pa)
    Vec3   pos_km{};                  // ECEF
    double alt_km = 0, lat_deg = 0, lon_deg = 0;
    double speed = 0, vspeed = 0;     // relative to the ground
    double accel = 0;
    double target_range_km = 0;       // great circle, ground point -> aim point
    double pitch_deg = 0;             // nose above the local horizon
    double gimbal_deg = 0;            // total nozzle deflection
    double gimbal_x_deg = 0, gimbal_y_deg = 0;   // deflection toward body +X / +Y
    Vec3   rates_dps{};               // body roll / pitch / yaw rates
    std::vector<double> delta_deg;    // deflection of each fin without cant, empty if the active stage has none that move
    double delta_max_deg = 0;

    bool has_target_vehicle = false;
    std::optional<HudTarget> target;  // empty without a target vehicle, or once either is lost

    const FlightRecord* record = nullptr;   // its events and flight profile
    const char* view_name = "";             // camera mode

    // Overlay toggles (number keys), in key order.
    struct Toggle { int key; const char* name; bool on; };
    std::vector<Toggle> toggles;
    bool show_telemetry = true;
    bool show_labels    = true;
    bool show_fins      = true;
};

// Everything needed to draw the Earth for one frame. The backend owns the mesh,
// texture(s), and shader; the renderer supplies the placement and lighting.
struct EarthFrame {
    RMat4 model;           // ECI-metre sphere -> view
    RVec3 sun_dir;         // unit view-space direction TO the sun
    RVec3 center;          // view-space sphere centre (km)
    RVec3 cam_pos;         // view-space camera position (km)
    // `center` again in double. At ~6400 km a float only resolves ~0.5 m, which
    // is visible between the ground and a rocket sitting on it; the terrain
    // anchors its chunks from this instead.
    Vec3  center_km;
    // Where rockets, pads and aim points meet the ground (view km). The sim's Earth
    // is a plain sphere, so a backend with terrain levels it to sea level here.
    std::vector<RVec3> level_spots;
};

// The sun and moon at their real positions and sizes, from the ephemeris, for
// backends that draw them.
struct SkyFrame {
    RVec3 sun, moon;                 // centres, view space (km)
    float sun_radius, moon_radius;   // km
    RVec3 sun_dir;                   // unit view-space direction from the Earth to the sun
};

}
