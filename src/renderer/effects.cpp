#include "effects.hpp"
#include "rocket_frame.hpp"
#include "../sim/inc/ins.hpp"
#include <algorithm>
#include <cmath>
#include <utility>

namespace renderer {

namespace {

constexpr double kPuffLife  = 45.0;    // sim s
constexpr double kPuffEvery = 0.12;    // sim s
constexpr double kStageLife = 900.0;   // sim s
constexpr size_t kMaxPuffs  = 1500;
constexpr size_t kMaxStages = 64;
constexpr int    kRing      = 14;

} // namespace

void Effects::drop(const RocketSnapshot& a) {
    // Every stage below the new active one goes; in practice that's one.
    if (a.stack.empty() || stages_.size() >= kMaxStages) return;
    const StageShape& sh = a.stack.front();
    const Vec3 nose = rotate_by_quat(a.q_rocket, { 0, 0, 1 });
    const Vec3 mid  = a.r - nose * (a.length - a.cm_dist - 0.5 * sh.length);

    const double half = 0.5 * planet::EARTH.rotation_rate * a.t;
    Stage s;
    s.shape = sh;
    s.r     = ecef_to_eci(mid, a.t);
    s.v     = ecef_to_eci(a.v - nose * 4.0, a.t);
    s.q     = Quat{ std::cos(half), 0, 0, std::sin(half) } * a.q_rocket;
    s.spin  = a.w + Vec3{ 0.07, count_++ % 2 ? 0.05 : -0.05, 0.02 };
    s.born  = s.t = a.t;
    stages_.push_back(s);
}

void Effects::Update(const std::vector<RocketSnapshot>& rockets, const FlightLog& log) {
    if (rockets.empty()) return;
    const double t = rockets.front().t;

    for (const RocketSnapshot& s : rockets) {
        RocketSnapshot& last = last_.try_emplace(s.id, s).first->second;
        const RocketSnapshot from = std::exchange(last, s);
        if (s.active_stage > from.active_stage && !s.exploded) drop(from);

        const double alt = altitudeOf(s.r), air = std::exp(-std::max(alt, 0.0) / 8000.0);
        const float  thrust = log.Of(s).thrust;
        if (s.exploded || s.throttle <= 0.0 || air < 0.03) continue;
        const Vec3 aft = rotate_by_quat(s.q_rocket, { 0, 0, -1 });
        const Vec3 tail = aft * (s.length - s.cm_dist + s.radius * 4.0);
        // Several sim steps pass per frame, so fill in the path flown since the last one.
        double& next = nextPuff_[s.id];
        next = std::max(next, from.t);
        for (; next <= s.t; next += kPuffEvery) {
            const double u = s.t > from.t ? (next - from.t) / (s.t - from.t) : 1.0;
            puffs_.push_back({ from.r + (s.r - from.r) * u + tail, aft, next, (float)s.radius,
                               (float)std::sqrt(air) * thrust, (float)(count_++ % 97) });
        }
    }

    std::erase_if(puffs_, [&](const Puff& p) { return t - p.born > kPuffLife; });
    if (puffs_.size() > kMaxPuffs) puffs_.erase(puffs_.begin(), puffs_.end() - kMaxPuffs);

    for (Stage& s : stages_) {
        const double span = t - s.t;
        const int    n    = std::clamp((int)std::ceil(span / 0.5), 0, 50);
        for (int i = 0; i < n; ++i) {
            const double dt = span / n;
            const Vec3 mid = s.r + s.v * (dt / 2);
            s.v += INS::gravity_eci(mid) * dt;
            s.r = mid + s.v * (dt / 2);
        }
        s.q = (s.q + s.q * Quat{ 0, s.spin.x, s.spin.y, s.spin.z } * (0.5 * span)).normalize();
        s.t = t;
    }
    std::erase_if(stages_, [&](const Stage& s) { return altitudeOf(s.r) < 0.0 || t - s.born > kStageLife; });
}

void Effects::Draw(const Scene& s) {
    if (s.rockets.empty()) return;
    const double t = s.rockets.front().t;

    // Smoke: uneven rings that widen, thin out and fade.
    lines_.clear();
    struct Corner { float c, s, c3, s3, c5, s5; };   // cos and sin of a, 3a and 5a
    static const std::vector<Corner> ring = [] {
        std::vector<Corner> r;
        for (int k = 0; k <= kRing; ++k) {
            const float a = (float)consts::TAU * (k % kRing) / kRing;
            r.push_back({ std::cos(a), std::sin(a), std::cos(3*a), std::sin(3*a), std::cos(5*a), std::sin(5*a) });
        }
        return r;
    }();
    for (const Puff& p : puffs_) {
        const float age = (float)((t - p.born) / kPuffLife);
        if (age < 0.0f || age >= 1.0f) continue;
        const float fade = p.alpha * (1.0f - age) * (1.0f - age);
        const RColor c = { 170, 170, 170, (unsigned char)(fade * 190.0f) };
        if (c.a < 3) continue;
        const float R  = p.radius * (1.3f + 14.0f * std::sqrt(age)) * (float)consts::M_TO_KM;
        const RVec3 o  = s.view.at(p.p), ax = ViewSpace::dir(p.axis);
        const RVec3 e1 = rmath::normalize(rmath::cross(ax, std::fabs(ax.y) < 0.9f ? RVec3{ 0, 1, 0 } : RVec3{ 1, 0, 0 }));
        const RVec3 e2 = rmath::cross(ax, e1);
        const float c1 = std::cos(p.phase), s1 = std::sin(p.phase), c2 = c1*c1 - s1*s1, s2 = 2*s1*c1;
        RVec3 prev{};
        for (int k = 0; k <= kRing; ++k) {
            const Corner& q = ring[k];
            const float r = R * (1.0f + age * (0.35f * (q.s3*c1 + q.c3*s1) + 0.2f * (q.s5*c2 - q.c5*s2)));
            const RVec3 cur = rmath::add(rmath::add(o, e1, r * q.c), e2, r * q.s);
            if (k) { lines_.push_back({ prev, c }); lines_.push_back({ cur, c }); }
            prev = cur;
        }
    }
    s.backend.DrawLines(lines_.data(), lines_.size(), 1.0f);

    for (const Stage& d : stages_) {
        RocketSnapshot st;
        st.t           = t;
        st.r           = ecef_to_eci(d.r, -t);
        st.v           = ecef_to_eci(d.v, -t);
        const double h = 0.5 * planet::EARTH.rotation_rate * t;
        st.q_rocket    = Quat{ std::cos(h), 0, 0, -std::sin(h) } * d.q;
        st.stack       = { d.shape };
        st.length      = st.engine_dist = d.shape.length;
        st.cm_dist     = 0.5 * d.shape.length;
        st.radius      = d.shape.geometry.radius;
        RocketFrame f  = makeRocketFrame(st, s.view, 0.0f, -1.0, s.backend.Time());
        f.debris = true;
        s.backend.DrawRocket(f);
    }
}

}
