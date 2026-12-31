#include "proximity.hpp"
#include "text.hpp"
#include "view.hpp"
#include "../sim/inc/ins.hpp"
#include <algorithm>
#include <cmath>

namespace renderer {

namespace {

constexpr double kNear      = 1e3;      // m, docking rows show inside this
constexpr double kFar       = 50e3;     // m, orbit rows show outside this
constexpr double kLookAhead = 6000.0;   // s, about one low orbit
constexpr double kMaxStep   = 10.0;     // s

// A hull as the sim's collision check sees it: every point within R of the line
// from a to a + d. Relative to the centre of mass.
struct Capsule { Vec3 a, d; double R; };

Vec3 noseDir(const RocketSnapshot& s) { return rotate_by_quat(s.q_rocket, { 0, 0, 1 }); }

Capsule capsule(const RocketSnapshot& s) {
    const Vec3 u = noseDir(s);
    const double L = s.length + s.nose_length, inset = std::min(s.radius, L / 2);
    return { u * (inset - (s.length - s.cm_dist)), u * (L - 2 * inset), s.radius };
}

// Closest points of two hulls' centre lines, each relative to its own centre of
// mass, and the line from the first to the second.
struct Closest { Vec3 p1, p2, line; double gap; };

/**
 * @brief shortest distance between two hulls, the same way as Rocket::hits
 * @param dr from the first centre of mass to the second (m)
 */
Closest closest(const Capsule& A, const Capsule& B, const Vec3& dr) {
    const Vec3 dp = A.a - B.a - dr;
    const double a = A.d.dot(A.d), b = A.d.dot(B.d), c = A.d.dot(dp);
    const double e = B.d.dot(B.d), f = B.d.dot(dp), denom = a * e - b * b;
    double s1 = denom > 1e-12 * a * e ? std::clamp((b * f - c * e) / denom, 0.0, 1.0) : 0.0;
    const double s2 = e > 0 ? std::clamp((b * s1 + f) / e, 0.0, 1.0) : 0.0;
    s1 = a > 0 ? std::clamp((b * s2 - c) / a, 0.0, 1.0) : 0.0;
    const Vec3 line = B.d * s2 - A.d * s1 - dp;
    return { A.a + A.d * s1, B.a + B.d * s2, line, line.mag() - A.R - B.R };
}

void coast(Vec3& r, Vec3& v, double dt) {
    auto grav = INS::gravity_eci;   // symmetric about the pole, so ECEF axes work too
    const Vec3 k1r = v,               k1v = grav(r);
    const Vec3 k2r = v + k1v*(dt/2),  k2v = grav(r + k1r*(dt/2));
    const Vec3 k3r = v + k2v*(dt/2),  k3v = grav(r + k2r*(dt/2));
    const Vec3 k4r = v + k3v*dt,      k4v = grav(r + k3r*dt);
    r += (k1r + k2r*2 + k3r*2 + k4r) * (dt/6);
    v += (k1v + k2v*2 + k3v*2 + k4v) * (dt/6);
}

// Smallest u in [0, hi] where `test` holds, if it turns true once and is true at hi.
template <class F> double firstWhere(F test, double hi) {
    double lo = 0.0;
    for (int i = 0; i < 30; ++i) {
        const double mid = 0.5 * (lo + hi);
        (test(mid) ? hi : lo) = mid;
    }
    return hi;
}

/**
 * @brief finds the next pass closer than now, or the first contact, if both coast
 * @param out gets miss and t_ca, untouched if there is none within kLookAhead
 */
void nextPass(const RocketSnapshot& s, const RocketSnapshot& tgt, HudTarget& out) {
    const Capsule A = capsule(s), B = capsule(tgt);   // attitudes held as they are
    Vec3 r1 = s.r, v1 = s.v, r2 = tgt.r, v2 = tgt.v;
    const double now = closest(A, B, r2 - r1).gap;
    if (now <= 0.0) { out.miss = out.t_ca = 0.0; return; }

    double dt = 0.1;
    for (double t = 0.0; t < kLookAhead; t += dt) {
        dt = std::min(dt * 1.15, kMaxStep);
        const Vec3 d0 = r2 - r1;
        coast(r1, v1, dt);
        coast(r2, v2, dt);
        if (altitudeOf(r1) < 0.0 || altitudeOf(r2) < 0.0) return;

        // Relative motion is as good as straight within a step.
        const Vec3 d = r2 - r1 - d0;
        auto at = [&](double u) { return closest(A, B, d0 + d * u); };
        auto opening = [&](double u) { return at(u).line.dot(d) > 0.0; };
        double u = opening(1.0) ? firstWhere(opening, 1.0) : 1.0;
        const double gap = at(u).gap;
        if (gap <= 0.0) u = firstWhere([&](double k) { return at(k).gap <= 0.0; }, u);
        else if (u == 1.0 || gap > 0.99 * now) continue;
        out.miss = std::max(gap, 0.0);
        out.t_ca = t + dt * u;
        return;
    }
}

std::string distance(double m) {
    const double a = std::fabs(m);
    return a < 100.0 ? fmt("%.2f M", m) : a < 10e3 ? fmt("%.1f M", m) : fmt("%.2f KM", m * consts::M_TO_KM);
}

std::string sided(double m, const char* plus, const char* minus) {
    return distance(std::fabs(m)) + " " + (m >= 0.0 ? plus : minus);
}

} // namespace

HudTarget measureTarget(const RocketSnapshot& s, const RocketSnapshot& tgt) {
    HudTarget t;
    const Vec3 p = s.r - tgt.r;
    const Vec3 w1 = rotate_by_quat(s.q_rocket, s.w), w2 = rotate_by_quat(tgt.q_rocket, tgt.w);

    // Range between the hulls, and its rate from the two closest points.
    const Closest c = closest(capsule(s), capsule(tgt), -p);
    const Vec3 n = c.line.mag() > 1e-9 ? c.line.unit() : noseDir(s);
    t.range   = std::max(c.gap, 0.0);
    t.closing = n.dot(s.v + w1.cross(c.p1) - tgt.v - w2.cross(c.p2));

    // The target's orbital frame: R up, T forward, N along the orbit normal.
    const Vec3 h = tgt.r.cross(tgt.v), h_s = s.r.cross(s.v);
    const Vec3 R = tgt.r.unit(), N = h.mag() > 1.0 ? h.unit() : Vec3{ 0, 0, 1 }, T = N.cross(R);
    t.along  = p.dot(T);
    t.cross  = -p.dot(N);
    t.radial = p.dot(R);

    // Drift is measured in that turning frame, so holding station reads zero.
    const Vec3 v_rel = s.v - tgt.v - (h / tgt.r.dot(tgt.r)).cross(p);
    t.drift = (v_rel - n * n.dot(v_rel)).mag();

    nextPass(s, tgt, t);

    t.docking = t.range < kNear;
    t.distant = t.range > kFar;
    if (t.docking) {
        const Quat to_body = s.q_rocket.conjugate();
        const Vec3 u1 = noseDir(s), u2 = noseDir(tgt);
        const Vec3 want = rotate_by_quat(to_body, -u2);   // where our nose should point
        const double side = std::hypot(want.x, want.y);
        t.align_deg   = std::atan2(side, want.z) * consts::RAD_TO_DEG;
        t.align_x_deg = side > 1e-12 ? t.align_deg * want.x / side : t.align_deg;
        t.align_y_deg = side > 1e-12 ? t.align_deg * want.y / side : 0.0;

        const Vec3 e = p + u1 * (s.cm_dist + s.nose_length) - u2 * (tgt.cm_dist + tgt.nose_length);
        const Vec3 off = u2 * e.dot(u2) - e;   // from our nose to the target's axis
        const Vec3 off_body = rotate_by_quat(to_body, off);
        t.offset   = off.mag();
        t.offset_x = off_body.x;
        t.offset_y = off_body.y;
        t.rate_dps = (w1 - w2).mag() * consts::RAD_TO_DEG;
    }
    if (t.distant) {
        t.phase_deg  = std::atan2(s.r.dot(T), s.r.dot(R)) * consts::RAD_TO_DEG;
        t.dalt       = s.r.mag() - tgt.r.mag();
        t.dplane_deg = std::atan2(h_s.cross(h).mag(), h_s.dot(h)) * consts::RAD_TO_DEG;
    }
    return t;
}

std::vector<TargetRow> targetRows(const HudTarget& t) {
    // Amber above 0.1% of the range per second, but never below a gentle contact speed.
    const bool fast = t.closing > std::max(1e-3 * t.range, 0.1);
    const int  s    = (int)t.t_ca;
    std::vector<TargetRow> rows = {
        { "RANGE",   distance(t.range) },
        { "CLOSING", fmt("%+.2f M/S", t.closing), fast },
        { "DRIFT",   fmt("%.2f M/S", t.drift) },
        { "MISS",    t.t_ca < 0.0 ? "--" : t.miss > 0.0 ? distance(t.miss) : "CONTACT" },
        { "T-CA",    t.t_ca < 0.0 ? "--" : fmt("%02d:%02d:%02d", s / 3600, (s / 60) % 60, s % 60) },
    };
    // Straight axes stop making sense once the orbit curves away under them.
    if (t.distant) {
        rows.push_back({ "PHASE",  fmt("%.2f° %s", std::fabs(t.phase_deg), t.phase_deg >= 0.0 ? "FWD" : "AFT") });
        rows.push_back({ "ΔALT",   sided(t.dalt, "UP", "DN") });
        rows.push_back({ "ΔPLANE", fmt("%.3f°", t.dplane_deg) });
    } else {
        rows.push_back({ "ALONG",  sided(t.along, "FWD", "AFT") });
        rows.push_back({ "CROSS",  sided(t.cross, "R", "L") });
        rows.push_back({ "RADIAL", sided(t.radial, "UP", "DN") });
    }
    if (t.docking) {
        rows.push_back({ "ALIGN",    fmt("%.2f°", t.align_deg) });
        rows.push_back({ "OFFSET",   distance(t.offset) });
        rows.push_back({ "REL RATE", fmt("%.2f °/S", t.rate_dps) });
    }
    return rows;
}

}
