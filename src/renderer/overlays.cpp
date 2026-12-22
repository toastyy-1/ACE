#include "overlays.hpp"
#include "geometry.hpp"
#include "text.hpp"
#include <algorithm>
#include <cmath>

namespace renderer {

namespace {

constexpr float  kWidth    = 2.0f;
constexpr double kPadShown = 40.0;   // km, the pad is drawn within this range, a pin past it

} // namespace

void Overlays::Init(RenderBackend& b) {
    sphere_ = b.CreateMesh(geom::buildSphere(1.0f, 8, 12));
    cone_   = b.CreateMesh(geom::buildCone(10));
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
    // Forces are per unit mass on one shared log scale so they compare at a glance:
    // 1 g is one unit, 3 g two, 7 g three. Gravity includes the sun and moon; the
    // ground's push is whatever the rest don't account for. Velocity is a fixed length.
    const RColor kDrag = { 255, 40, 40, 255 };
    lines_.clear();
    for (size_t i = 0; i < s.rockets.size(); ++i) {
        const RocketSnapshot& r = s.rockets[i];
        if (r.exploded) continue;
        const RVec3 o = s.view.at(r.r);
        const float unit = s.Range(o) * 0.1f;

        auto arrow = [&](const Vec3& dir, float len, RColor c, const char* label) {
            const RVec3 d = ViewSpace::dir(dir);
            if (len < unit * 0.01f || rmath::length(d) < 0.5f) return;
            const RVec3 tip  = rmath::add(o, d, len);
            const float head = std::fmin(unit * 0.12f, len * 0.4f);
            const RVec3 base = rmath::add(tip, d, -head);
            lines_.push_back({ o, c });
            lines_.push_back({ base, c });
            Material m;
            m.color = c;
            s.backend.DrawModel(cone_, rmath::orientCone(base, tip, head * 0.35f), m);
            if ((int)i == s.primary) s.backend.DrawLabel(tip, label, c);
        };
        auto force = [&](const Vec3& a, RColor c, const char* name) {
            const double g = a.mag() / consts::g0;
            arrow(a, unit * (float)std::log2(1.0 + g), c, fmt("%s %.2f G", name, g));
        };
        arrow(r.v, unit * 1.5f, kYellow, fmt("VEL %.0f M/S", r.v.mag()));
        force(r.a_thrust, kGreen,  "THR");
        force(r.a_grav,   kOrange, "GRAV");
        force(r.a_drag,   kDrag,   "DRAG");
        force(r.a - r.a_grav - r.a_thrust - r.a_drag, kWhite, "GND");
    }
    s.backend.DrawLines(lines_.data(), lines_.size(), kWidth);
}

}
