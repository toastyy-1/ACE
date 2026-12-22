#include "trajectory.hpp"
#include "text.hpp"
#include "../sim/inc/ins.hpp"
#include <algorithm>
#include <cmath>
#include <utility>

namespace renderer {

namespace {

constexpr int    kEllipsePoints = 360;
constexpr int    kMaxSteps = 4000;
constexpr double kMaxAngle = consts::TAU / 1000.0;   // longest step, as orbital angle
constexpr double kMaxRange = 2.0e9;                  // m, past the moon

std::string altitudeLabel(const char* name, const Vec3& r) {
    return fmt("%s %.1f KM", name, altitudeOf(r) * consts::M_TO_KM);
}

} // namespace

void Predictor::solve(const RocketSnapshot& s, Path& out) {
    out.pts.clear();
    out.ts.clear();
    out.marks.clear();
    out.fixed = false;

    const double gm = planet::EARTH.gm;
    const Vec3 r0 = ecef_to_eci(s.r, s.t), v0 = ecef_to_eci(s.v, s.t);
    const Vec3 h = r0.cross(v0);
    const Vec3 ecc = (r0 * (v0.dot(v0) - gm / r0.mag()) - v0 * r0.dot(v0)) / gm;
    const double e = ecc.mag(), p = h.dot(h) / gm;
    out.pts.push_back(r0);

    if (e < 1.0 && p / (1.0 + e) > planet::EARTH.radius) {
        const Vec3 P = e > 1e-9 ? ecc / e : r0.unit();   // toward periapsis (anywhere, on a circle)
        const Vec3 Q = h.unit().cross(P);
        const double nu0 = std::atan2(r0.dot(Q), r0.dot(P)), step = consts::TAU / kEllipsePoints;
        auto at = [&](double d) {
            const double nu = nu0 + d;
            out.pts.push_back((P * std::cos(nu) + Q * std::sin(nu)) * (p / (1.0 + e * std::cos(nu))));
        };
        // Steps halve toward the rocket at both ends, so the line beside it stays true at any zoom.
        for (int j = 16; j >= 1; --j) at(step / (1 << j));
        for (int k = 1; k < kEllipsePoints; ++k) at(step * k);
        for (int j = 1; j <= 16; ++j) at(consts::TAU - step / (1 << j));
        out.pts.push_back(r0);
        if (e > 0.002) {   // a near circular orbit's apsides have no real direction
            const Vec3 pe = P * (p / (1.0 + e)), ap = P * (-p / (1.0 - e));
            out.marks.push_back({ ap, false, altitudeLabel("AP", ap) });
            out.marks.push_back({ pe, false, altitudeLabel("PE", pe) });
        }
        return;
    }

    // RK4 with steps that start short and grow to a fixed share of the local period.
    auto grav = INS::gravity_eci;
    out.ts.push_back(s.t);
    Vec3 r = r0, v = v0;
    double t = 0, dt = 0.2;
    bool impact = false;
    for (int i = 0; i < kMaxSteps && !impact && r.mag() < kMaxRange; ++i) {
        const double rm = r.mag();
        dt = std::min(dt * 1.15, kMaxAngle * std::sqrt(rm * rm * rm / gm));
        const Vec3 k1r = v,               k1v = grav(r);
        const Vec3 k2r = v + k1v*(dt/2),  k2v = grav(r + k1r*(dt/2));
        const Vec3 k3r = v + k2v*(dt/2),  k3v = grav(r + k2r*(dt/2));
        const Vec3 k4r = v + k3v*dt,      k4v = grav(r + k3r*dt);
        r += (k1r + k2r*2 + k3r*2 + k4r) * (dt/6);
        v += (k1v + k2v*2 + k3v*2 + k4v) * (dt/6);
        t += dt;
        const double below = altitudeOf(r);
        if (below <= 0.0) {   // back up to where it crosses the ground
            const double h0 = altitudeOf(out.pts.back());
            const double u  = h0 > 0.0 ? h0 / (h0 - below) : 0.0;
            r = out.pts.back() + (r - out.pts.back()) * u;
            t = out.ts.back() - s.t + dt * u;
            impact = true;
        }
        out.pts.push_back(r);
        out.ts.push_back(s.t + t);
    }
    if (!impact) return;
    if (t < 3.0) { out.pts.clear(); out.ts.clear(); return; }   // on the pad or about to touch down

    size_t hi = 0;
    for (size_t k = 1; k < out.pts.size(); ++k) if (out.pts[k].mag() > out.pts[hi].mag()) hi = k;
    const std::string apex = altitudeLabel("AP", out.pts[hi]);
    for (size_t k = 0; k < out.pts.size(); ++k) out.pts[k] = eci_to_ecef(out.pts[k], out.ts[k]);
    out.fixed = true;
    if (hi > 0 && hi + 1 < out.pts.size()) out.marks.push_back({ out.pts[hi], false, apex });
    const int sec = (int)t;
    out.marks.push_back({ out.pts.back(), true, fmt("IMPACT %02d:%02d:%02d", sec / 3600, (sec / 60) % 60, sec % 60) });
}

void Predictor::Update(const std::vector<RocketSnapshot>& rockets, int primary, double now) {
    std::unordered_map<int, Path> kept;
    for (size_t i = 0; i < rockets.size(); ++i) {
        const RocketSnapshot& s = rockets[i];
        if (s.exploded) continue;
        const bool sel = (int)i == primary;
        Path path;
        if (auto it = paths_.find(s.id); it != paths_.end()) path = std::move(it->second);
        // An ellipse is cheap and starts at the rocket, so the selected one is always fresh.
        if (now >= path.due || (sel && path.ts.empty())) {
            solve(s, path);
            path.due = now + (sel ? 0.05 : 0.25 + 0.002 * rockets.size() + 0.01 * (i % 16));
        }
        kept.emplace(s.id, std::move(path));
    }
    paths_ = std::move(kept);
}

void Predictor::Draw(const Scene& s) {
    if (s.rockets.empty()) return;
    lines_.clear();

    const RVec3 fwd = rmath::normalize(rmath::sub(s.cam.target, s.cam.position));
    const RVec3 rt  = rmath::normalize(rmath::cross(fwd, s.cam.up));
    const RVec3 up  = rmath::cross(rt, fwd);

    for (size_t i = 0; i < s.rockets.size(); ++i) {
        const RocketSnapshot& st = s.rockets[i];
        auto it = paths_.find(st.id);
        if (it == paths_.end() || it->second.pts.empty()) continue;
        const Path&  path = it->second;
        const bool   sel  = (int)i == s.primary;
        const RColor col  = sel ? kYellow : kGray;

        const double th = planet::EARTH.rotation_rate * st.t, c = std::cos(th), n = std::sin(th);
        auto place = [&](const Vec3& p) {
            return s.view.at(path.fixed ? p : Vec3{ c * p.x + n * p.y, c * p.y - n * p.x, p.z });
        };

        const RVec3 here = s.view.at(st.r);
        RVec3 prev = here;
        for (size_t k = 1; k < path.pts.size(); ++k) {
            if (!path.ts.empty() && path.ts[k] <= st.t) continue;   // already flown
            const RVec3 cur = place(path.pts[k]);
            lines_.push_back({ prev, col });
            lines_.push_back({ cur, col });
            prev = cur;
        }
        if (!sel) continue;

        for (const Mark& m : path.marks) {   // small screen-facing diamonds, a cross where it lands
            const RVec3 q  = place(m.p);
            const float sz = s.Range(q) * 0.008f;
            const RVec3 a  = m.cross ? rmath::normalize(rmath::add(rt, up)) : rt;
            const RVec3 b  = m.cross ? rmath::normalize(rmath::sub(up, rt)) : up;
            const RVec3 k[4] = { rmath::add(q, a, sz), rmath::add(q, b, sz), rmath::add(q, a, -sz), rmath::add(q, b, -sz) };
            for (int j = 0; j < (m.cross ? 2 : 4); ++j) {
                lines_.push_back({ k[j], col });
                lines_.push_back({ k[m.cross ? j + 2 : (j + 1) % 4], col });
            }
            // A label that would sit on top of the rocket is left off.
            if (rmath::length(rmath::sub(q, here)) > s.Range(q) * 0.04f && !s.BehindEarth(q))
                s.backend.DrawLabel(q, m.label.c_str(), col);
        }
    }
    s.backend.DrawLines(lines_.data(), lines_.size(), 2.0f);
}

}
