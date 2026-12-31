#include "renderer.hpp"
#include "hud_data.hpp"
#include "proximity.hpp"
#include "rocket_frame.hpp"
#include "../sim/inc/config.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>

namespace renderer {

Renderer::Renderer(RenderBackend& backend, SimBridge& bridge, const std::string& setup_dir) : backend_(backend), bridge_(bridge) {
    backend_.Init(1920, 1080, "Trajectory Sim");
    overlays_.Init(backend_);
    // Without a kernel there's just no sun or moon; the sim reports it if it needs one.
    const SimConfig cfg = load_sim_config(setup_dir + "/sim.yaml");
    if (FILE* f = std::fopen(cfg.ephemeris.c_str(), "rb")) {
        std::fclose(f);
        have_ephem_ = ephem_.load(cfg.ephemeris, cfg.epoch);
    }
    for (const RocketEntry& r : load_rocket_config(setup_dir + "/rocket.yaml"))
        if (!r.target_vehicle.empty()) target_vehicle_[r.name] = r.target_vehicle;
}

Renderer::~Renderer() { backend_.Shutdown(); }

void Renderer::Run() {
    bool ready = false;
    while (!backend_.ShouldClose()) {
        const double now = backend_.Time(), dt = std::min((double)backend_.FrameTime(), 0.1);

        rockets_ = playback_.Update(bridge_.Latest(), now, dt);
        for (RocketSnapshot& r : rockets_) r = toEcef(std::move(r));
        explosions_.Update(rockets_, primary_id_, dt);
        primary_ = 0;
        for (size_t i = 0; i < rockets_.size(); ++i) if (rockets_[i].id == primary_id_) primary_ = (int)i;
        if (!rockets_.empty()) primary_id_ = rockets_[primary_].id;

        log_.Update(rockets_, now, dt);
        handleInput(dt);
        trails_.Update(rockets_);
        effects_.Update(rockets_, log_);
        if (toggles_[kTrajectory].on) predictor_.Update(rockets_, primary_, now);
        drawFrame(dt);

        // The backend has loaded everything once a frame is out: let the sim go.
        if (!ready) bridge_.SetReady();
        ready = true;
    }
}

CameraTarget Renderer::target() const {
    CameraTarget t;
    if (rockets_.empty()) return t;
    const RocketSnapshot& r = rockets_[primary_];
    const FlightRecord&   f = log_.Of(r);
    t.r       = r.r;
    t.air_v   = airVelocity(r);
    t.pad     = r.start.origin_r_eci;
    t.aim     = r.start.target_r_ecef;
    t.has_pad = f.from_ground;
    t.size    = std::max(r.length + r.nose_length, 2.0 * r.radius);
    t.blast   = explosions_.Reach(r.id);
    return t;
}

void Renderer::handleInput(double dt) {
    const FrameInput in = backend_.PollInput();
    if (in.toggle >= 1 && in.toggle <= (int)std::size(toggles_)) toggles_[in.toggle - 1].on ^= true;

    if (rockets_.size() > 1 && (in.next_target || in.prev_target)) {
        const int  n    = (int)rockets_.size();
        const Vec3 from = rockets_[primary_].r;
        primary_    = (primary_ + (in.next_target ? 1 : n - 1)) % n;
        primary_id_ = rockets_[primary_].id;
        camera_.Retarget(from, rockets_[primary_].r);
    }
    camera_.Input(in, dt, target());
}

void Renderer::drawFrame(double dt) {
    ViewSpace view;
    if (!rockets_.empty()) view.origin = rockets_[primary_].r;
    RCamera cam = camera_.Update(target(), view, dt);
    explosions_.Shake(cam, view);
    const Scene s{ backend_, view, cam, rockets_, log_, primary_ };

    // Near follows the closest thing in view, far reaches just past the planet.
    const float R       = (float)planet::EARTH.radius_km();
    const float toEarth = rmath::length(rmath::sub(cam.position, view.at({ 0, 0, 0 })));
    const float toFocus = rmath::length(rmath::sub(cam.position, cam.target));
    backend_.SetClipPlanes(std::max(std::min(toEarth - R, toFocus - 0.02f) * 0.5f, 0.001f), toEarth + 2.5f * R);

    // Built first: the light of an explosion falls on everything else.
    RVec3 sun{};
    const bool has_sun = have_ephem_ && !rockets_.empty();
    if (has_sun) sun = ViewSpace::dir(eci_to_ecef(ephem_.sun(rockets_[primary_].t), rockets_[primary_].t));
    const ExplosionFrame* blasts = explosions_.Build(view, cam, has_sun ? &sun : nullptr, primary_id_);

    backend_.BeginFrame(kBlack);
    if (blasts) backend_.SetExplosions(*blasts);
    backend_.Begin3D(cam);
    drawSky(s);
    drawEarth(s);
    if (toggles_[kPads].on)  overlays_.DrawSites(s);
    if (toggles_[kDebug].on) {
        overlays_.DrawEciAxes(s);
        overlays_.DrawBodyAxes(s);
    }
    if (toggles_[kTrajectory].on) predictor_.Draw(s);
    if (toggles_[kPath].on)       trails_.Draw(s);
    if (toggles_[kEffects].on)    effects_.Draw(s);
    drawRockets(s);
    if (blasts) backend_.DrawExplosions(*blasts);
    if (toggles_[kForces].on)     overlays_.DrawForces(s);
    if (toggles_[kFins].on)       overlays_.DrawFins(s);
    backend_.End3D();

    HudFrame hud = buildHud(s);
    addTarget(s, hud);
    for (size_t i = 0; i < std::size(toggles_); ++i) hud.toggles.push_back({ (int)i + 1, toggles_[i].name, toggles_[i].on });
    hud.show_telemetry = toggles_[kTelemetry].on;
    hud.show_labels    = toggles_[kLabels].on;
    hud.show_fins      = toggles_[kFins].on;
    hud.view_name      = camera_.Name();
    if (!backend_.DrawHud(hud)) drawBasicHud(backend_, hud);
    backend_.EndFrame();
}

void Renderer::addTarget(const Scene& s, HudFrame& hud) const {
    if (s.rockets.empty()) return;
    const RocketSnapshot& r = s.rockets[s.primary];
    const auto it = target_vehicle_.find(r.name);
    if (it == target_vehicle_.end()) return;
    hud.has_target_vehicle = true;
    for (const RocketSnapshot& o : s.rockets) {
        if (o.name != it->second || o.exploded || r.exploded) continue;
        hud.target = measureTarget(r, o);
        hud.target->label = s.log.Of(o).label;
        return;
    }
}

void Renderer::drawSky(const Scene& s) const {
    if (!have_ephem_ || s.rockets.empty()) return;
    const double t   = s.rockets[s.primary].t;
    const Vec3   sun = eci_to_ecef(ephem_.sun(t), t);
    SkyFrame f;
    f.sun         = s.view.at(sun);
    f.moon        = s.view.at(eci_to_ecef(ephem_.moon(t), t));
    f.sun_radius  = (float)(planet::SUN.radius * consts::M_TO_KM);
    f.moon_radius = (float)(planet::MOON.radius * consts::M_TO_KM);
    f.sun_dir     = ViewSpace::dir(sun);
    backend_.DrawSky(f);
}

void Renderer::drawEarth(const Scene& s) const {
    EarthFrame f;
    f.center_km = s.view.km({ 0, 0, 0 });
    f.center    = toF(f.center_km);
    f.cam_pos   = s.cam.position;
    f.model     = rmath::mul(rmath::translate(f.center), rmath::viewBasis((float)consts::M_TO_KM));
    // For backends that don't take the real sun from DrawSky: one that keeps the
    // rocket's side of the globe lit.
    const RVec3 up = rmath::normalize({ -f.center.x, -f.center.y, -f.center.z });
    f.sun_dir = rmath::normalize({ up.x * 0.55f + 0.5f, up.y * 0.55f + 0.45f, up.z * 0.55f + 0.35f });
    for (const RocketSnapshot& r : s.rockets) {
        if (altitudeOf(r.r) < 10e3) f.level_spots.push_back(s.view.at(r.r.unit() * planet::EARTH.radius));
        if (log_.Of(r).from_ground) f.level_spots.push_back(s.view.at(r.start.origin_r_eci));
        if (r.start.target_r_ecef.mag() > 1.0) f.level_spots.push_back(s.view.at(r.start.target_r_ecef));
    }
    backend_.DrawEarth(f);
}

void Renderer::drawRockets(const Scene& s) const {
    const double now = backend_.Time();
    for (const RocketSnapshot& r : s.rockets) {
        const FlightRecord& f = s.log.Of(r);
        backend_.DrawRocket(makeRocketFrame(r, s.view, f.thrust, f.exploded_at >= 0.0 ? now - f.exploded_at : -1.0, now));
    }
}

}
