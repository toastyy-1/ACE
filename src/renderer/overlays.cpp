#include "overlays.hpp"
#include "geometry.hpp"
#include "rocket_frame.hpp"
#include "text.hpp"
#include <algorithm>
#include <cmath>

namespace renderer {

namespace {

constexpr float  kWidth    = 2.0f;
constexpr double kPadShown = 40.0;   // km, the pad is drawn within this range, a pin past it

// Arrows. Green, magenta, amber and red already mean something else on the display.
constexpr RColor kVel    = { 255, 255, 255, 255 };
constexpr RColor kThrust = { 200, 255,  60, 255 };
constexpr RColor kGrav   = { 190, 150, 255, 255 };
constexpr RColor kDrag   = { 255, 140,  50, 255 };
constexpr RColor kGround = { 215, 195, 160, 255 };
constexpr double kMinG     = 0.05;   // weaker forces aren't shown
constexpr double kMinSpeed = 1.0;    // m/s
constexpr double kMinFinSize = 0.02;   // of the view, fins smaller than this aren't labelled

} // namespace

void Overlays::Init(RenderBackend& b) {
    sphere_ = b.CreateMesh(geom::buildSphere(1.0f, 8, 12));
}

void Overlays::pad(const Scene& s, const RocketSnapshot& r, const FlightRecord& f) {
    const Vec3 o  = r.start.origin_r_eci.unit() * planet::EARTH.radius;
    const Vec3 up = o.unit();
    Vec3 east = Vec3{ 0, 0, 1 }.cross(up);
    east = east.mag() > 1e-6 ? east.unit() : Vec3{ 1, 0, 0 };
    const Vec3 north = up.cross(east);
    auto at = [&](double e, double n, double u) { return s.view.at(o + east * e + north * n + up * u); };
    auto seg = [&](const RVec3& a, const RVec3& b, RColor c) { lines_.push_back({ a, c }); lines_.push_back({ b, c }); };

    // Concentric rings and a compass cross, sized to the rocket.
    const double L = std::max(f.pad_length, 2.0), R = f.pad_radius;
    const double lift = 0.02;
    for (double ring : { 0.6, 1.5, 3.0 }) {
        const int n = 48;
        for (int k = 0; k < n; ++k) {
            const double a = consts::TAU * k / n, b = consts::TAU * (k + 1) / n;
            seg(at(L * ring * std::cos(a), L * ring * std::sin(a), lift), at(L * ring * std::cos(b), L * ring * std::sin(b), lift), kGreen);
        }
    }
    for (int k = 0; k < 4; ++k) {
        const double c = std::cos(k * consts::TAU / 4), n = std::sin(k * consts::TAU / 4);
        seg(at(L * 0.6 * c, L * 0.6 * n, lift), at(L * 3.0 * c, L * 3.0 * n, lift), kGreen);
    }

    // Service tower beside the rocket: four legs, cross-braced.
    const double w = std::max(0.06 * L, 0.3), x0 = -(R * 2.5 + 2.0 * w), H = L * 1.08;
    const int bays = 9;
    const double cx[4] = { x0 - w, x0 + w, x0 + w, x0 - w }, cy[4] = { -w, -w, w, w };
    for (int i = 0; i < 4; ++i) {
        const int j = (i + 1) % 4;
        seg(at(cx[i], cy[i], 0), at(cx[i], cy[i], H), kGray);
        for (int k = 0; k < bays; ++k) {
            const double a = H * k / bays, b = H * (k + 1) / bays;
            seg(at(cx[i], cy[i], b), at(cx[j], cy[j], b), kGray);
            seg(at(cx[k % 2 ? i : j], cy[k % 2 ? i : j], a), at(cx[k % 2 ? j : i], cy[k % 2 ? j : i], b), kGray);
        }
    }
    // Arms, swung clear once it lifts off.
    for (double h : { 0.35, 0.7 }) {
        const double reach = -(R + 0.05) - (x0 + w);
        if (f.lifted) seg(at(x0 + w, w, L * h), at(x0 + w, w + reach, L * h), kGray);
        else          seg(at(x0 + w, 0, L * h), at(x0 + w + reach, 0, L * h), kGray);
    }
}

void Overlays::DrawSites(const Scene& s) {
    lines_.clear();
    // A stalk along the local vertical capped by a ball, the same size at any zoom.
    auto pin = [&](const Vec3& p, RColor c) {
        if (p.mag() < 1.0) return;
        const RVec3 base = s.view.at(p);
        const float range = s.Range(base);
        const RVec3 tip = rmath::add(base, ViewSpace::dir(p), range * 0.018f);
        lines_.push_back({ base, c });
        lines_.push_back({ tip, c });
        Material m;
        m.color = c;
        s.backend.DrawModel(sphere_, rmath::placeSphere(tip, range * 0.006f), m);
    };
    for (const RocketSnapshot& r : s.rockets) {
        const FlightRecord& f = s.log.Of(r);
        if (f.from_ground) {   // one that starts in space has no launch site
            const RVec3 o = s.view.at(r.start.origin_r_eci);
            if (rmath::length(rmath::sub(o, s.cam.position)) < kPadShown) pad(s, r, f);
            else pin(r.start.origin_r_eci, kGreen);
        }
        pin(r.start.target_r_ecef, kRed);
    }
    s.backend.DrawLines(lines_.data(), lines_.size(), kWidth);
}

void Overlays::DrawEciAxes(const Scene& s) {
    // Through the Earth's centre: X vernal equinox, Y 90E of it, Z north pole.
    if (s.rockets.empty()) return;
    const double L = planet::EARTH.radius * 1.5, t = s.rockets[s.primary].t;
    lines_.clear();
    auto axis = [&](const Vec3& v, RColor c) {
        lines_.push_back({ s.view.at(eci_to_ecef(-v, t)), c });
        lines_.push_back({ s.view.at(eci_to_ecef(v, t)), c });
    };
    axis({ L, 0, 0 }, kRed);
    axis({ 0, L, 0 }, kGreen);
    axis({ 0, 0, L }, kBlue);
    s.backend.DrawLines(lines_.data(), lines_.size(), kWidth);
}

void Overlays::DrawBodyAxes(const Scene& s) {
    lines_.clear();
    for (const RocketSnapshot& r : s.rockets) {
        const RVec3 o = s.view.at(r.r);
        const float L = s.Range(o) * 0.08f;
        auto axis = [&](const Vec3& v, RColor c) {
            lines_.push_back({ o, c });
            lines_.push_back({ rmath::add(o, ViewSpace::dir(rotate_by_quat(r.q_rocket, v)), L), c });
        };
        axis({ 1, 0, 0 }, kPink);
        axis({ 0, 1, 0 }, kLime);
        axis({ 0, 0, 1 }, kSkyBlue);   // nose
    }
    s.backend.DrawLines(lines_.data(), lines_.size(), kWidth);
}

void Overlays::DrawForces(const Scene& s) {
    // Forces are per unit mass on one log scale so they compare at a glance: 1 g is
    // one unit, 3 g two, 7 g three. Gravity includes the sun and moon; the ground's
    // push is whatever the rest don't account for. Velocity is a fixed length.
    if (s.rockets.empty()) return;
    const RocketSnapshot& r = s.rockets[s.primary];
    if (r.exploded) return;
    lines_.clear();

    const RVec3 o     = s.view.at(r.r);
    const float unit  = s.Range(o) * 0.1f, gap = unit * 0.2f;
    const RVec3 nose  = ViewSpace::dir(rotate_by_quat(r.q_rocket, { 0, 0, 1 }));
    const RVec3 toEye = rmath::normalize(rmath::sub(s.cam.position, o));
    const RVec3 right = rmath::normalize(rmath::cross(s.cam.up, toEye));

    // The hull around the centre of mass (km).
    double wide = r.radius;
    for (const StageShape& st : r.stack) wide = std::max(wide, st.geometry.radius + st.fins.s);
    const float half = (float)(wide * consts::M_TO_KM);
    const float fore = (float)((r.cm_dist + r.nose_length) * consts::M_TO_KM);
    const float aft  = (float)((r.length - r.cm_dist) * consts::M_TO_KM);

    // Gravity runs down one side of the hull as seen on screen, drag and the ground's
    // push down the other. Gravity takes the lower side, and only swaps once it's
    // clearly wrong, so an upright rocket doesn't flicker.
    RVec3 side = rmath::cross(nose, toEye);
    side = rmath::length(side) > 0.05f ? rmath::normalize(side) : right;
    if (rmath::dot(side, ViewSpace::dir(r.a_grav)) * lane_ < -0.08f) lane_ = -lane_;
    const RVec3 low  = rmath::add(o, side, lane_ * (half + gap));
    const RVec3 high = rmath::add(o, side, -lane_ * (half + gap));

    auto seg = [&](const RVec3& a, const RVec3& b, RColor c) { lines_.push_back({ a, c }); lines_.push_back({ b, c }); };
    // Text past the far end of an arrow, on the side away from the rocket.
    auto label = [&](const RVec3& end, const RVec3& out, RColor c, const char* text) {
        const bool left = rmath::dot(rmath::sub(end, o), right) < -unit * 0.1f;
        s.backend.DrawLabel(rmath::add(end, out, unit * 0.1f), text, c, left);
    };

    // A line with a small solid head, turned to face the camera.
    auto arrow = [&](const RVec3& tail, const RVec3& d, float len, RColor c) {
        const float head = std::fmin(unit * 0.16f, len * 0.5f);
        const RVec3 tip  = rmath::add(tail, d, len), neck = rmath::add(tip, d, -head);
        const RVec3 w    = rmath::normalize(rmath::cross(d, toEye));
        seg(tail, tip, c);
        const int strokes = 8;   // fanned from the tip, close enough to fill the head
        for (int i = 0; i <= strokes; ++i) seg(tip, rmath::add(neck, w, head * 0.35f * (2.0f * i / strokes - 1.0f)), c);
    };

    // `pushes` puts the arrow's tip at `at` instead of its tail.
    auto force = [&](const Vec3& a, const RVec3& at, bool pushes, RColor c, const char* name) {
        const double g = a.mag() / consts::g0;
        if (g < kMinG) return;
        const RVec3 d    = ViewSpace::dir(a);
        const float len  = unit * (float)std::log2(1.0 + g);
        const RVec3 tail = pushes ? rmath::add(at, d, -len) : at;
        arrow(tail, d, len, c);
        label(pushes ? tail : rmath::add(tail, d, len), rmath::scaled(d, pushes ? -1.0f : 1.0f), c, fmt("%s %.2f G", name, g));
    };

    // Thrust pushes on the nozzle, the ground on the base.
    const Vec3 push = rotate_by_quat(r.q_rocket, rotate_by_quat(r.q_engine, { 0, 0, 1 }));
    const Vec3 exit = r.r + rotate_by_quat(r.q_rocket, { 0, 0, r.cm_dist - r.engine_dist }) - push * bellLength(r);
    force(r.a_thrust, rmath::add(s.view.at(exit), ViewSpace::dir(push), -gap), true, kThrust, "THR");
    force(r.a_grav, low,  false, kGrav, "GRAV");
    force(r.a_drag, high, false, kDrag, "DRAG");
    force(r.a - r.a_grav - r.a_thrust - r.a_drag, rmath::add(high, nose, -aft), false, kGround, "GND");

    // Velocity over the ground, from where it leaves the hull.
    const Vec3 v = airVelocity(r);
    if (v.mag() > kMinSpeed) {
        const RVec3 d    = ViewSpace::dir(v);
        const float along = rmath::dot(d, nose), across = std::sqrt(std::max(0.0f, 1.0f - along * along));
        const float ends  = (along > 0.0f ? fore : aft) / std::max(std::fabs(along), 1e-3f);
        const RVec3 a    = rmath::add(o, d, std::min(ends, half / std::max(across, 1e-3f)) + gap);
        arrow(a, d, unit * 2.2f, kVel);
        label(rmath::add(a, d, unit * 2.2f), d, kVel, fmt("VEL %.0f M/S", v.mag()));
    }
    s.backend.DrawLines(lines_.data(), lines_.size(), kWidth, true);
}

void Overlays::DrawFins(const Scene& s) {
    if (s.rockets.empty()) return;
    const RocketSnapshot& r = s.rockets[s.primary];
    const FinSet* f = movingFins(r);
    if (!f) return;

    const StageShape& st = r.stack.front();
    const double y = st.geometry.radius + f->s;
    const RVec3  o = s.view.at(r.r);
    if (y * consts::M_TO_KM < kMinFinSize * s.Range(o)) return;

    const RVec3  toEye = rmath::normalize(rmath::sub(s.cam.position, o));
    const RVec3  right = rmath::normalize(rmath::cross(s.cam.up, toEye));
    const double z     = r.cm_dist - r.length + st.length - f->x_f - 0.5 * f->c_r;   // from the CoM
    for (int i = 0; i < f->N; i++) {
        const double phi  = consts::TAU * i / f->N;
        const Vec3   span = rotate_by_quat(r.q_rocket, { std::cos(phi), std::sin(phi), 0 });
        const RVec3  out  = ViewSpace::dir(span);
        const Vec3   tip  = r.r + rotate_by_quat(r.q_rocket, { 0, 0, z }) + span * y;
        const bool   far_side = rmath::dot(out, toEye) < -0.3f;
        s.backend.DrawLabel(s.view.at(tip), fmt("%d  %+.1f°", i, f->delta[i] * consts::RAD_TO_DEG),
                            far_side ? kGray : kWhite, rmath::dot(out, right) < 0.0f);
    }
}

}
