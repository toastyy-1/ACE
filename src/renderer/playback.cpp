#include "playback.hpp"
#include <algorithm>
#include <cmath>
#include <utility>

namespace renderer {

namespace {

constexpr size_t kHistory = 12;     // snapshots kept, enough to measure the sim's speed
constexpr double kLag     = 0.03;   // wall seconds shown behind the sim
constexpr double kMaxGap  = 30.0;   // sim seconds; wider gaps aren't interpolated

Vec3 mix(const Vec3& a, const Vec3& b, double u) { return a * (1.0 - u) + b * u; }

Quat mix(const Quat& a, const Quat& b, double u) {
    const double side = a.w*b.w + a.x*b.x + a.y*b.y + a.z*b.z < 0.0 ? -1.0 : 1.0;
    return (a * (1.0 - u) + b * (u * side)).normalize();
}

RocketSnapshot between(const RocketSnapshot& a, const RocketSnapshot& b, double u) {
    // Staging moves the CoM and changes the stack at once: don't blend across it.
    if (a.active_stage != b.active_stage || a.exploded != b.exploded) return u < 1.0 ? a : b;

    RocketSnapshot s = b;
    const double dt = b.t - a.t, u2 = u * u, u3 = u2 * u;
    s.t = a.t + dt * u;
    s.r = a.r * (2*u3 - 3*u2 + 1) + a.v * (dt * (u3 - 2*u2 + u)) + b.r * (3*u2 - 2*u3) + b.v * (dt * (u3 - u2));
    s.v = mix(a.v, b.v, u);
    s.a = mix(a.a, b.a, u);
    s.w = mix(a.w, b.w, u);
    s.a_grav   = mix(a.a_grav, b.a_grav, u);
    s.a_thrust = mix(a.a_thrust, b.a_thrust, u);
    s.a_drag   = mix(a.a_drag, b.a_drag, u);
    s.q_rocket = mix(a.q_rocket, b.q_rocket, u);
    s.q_engine = mix(a.q_engine, b.q_engine, u);
    s.mass    = a.mass    + (b.mass - a.mass) * u;
    s.fuel    = a.fuel    + (b.fuel - a.fuel) * u;
    s.cm_dist = a.cm_dist + (b.cm_dist - a.cm_dist) * u;
    return s;
}

} // namespace

const std::vector<RocketSnapshot>& Playback::Update(std::vector<RocketSnapshot> latest, double now, double dt) {
    if (latest.empty()) {   // not started yet, or nothing left flying
        queue_.clear();
        out_.clear();
        return out_;
    }
    const double t = latest.front().t;
    if (queue_.empty()) clock_ = t;
    if (queue_.empty() || t > queue_.back().t) {
        queue_.push_back({ t, now, std::move(latest) });
        if (queue_.size() > kHistory) queue_.pop_front();
    }

    // Follow the sim at its own measured speed, easing out any drift.
    const Entry& last = queue_.back();
    const double span = now - queue_.front().wall;
    const double rate = span > 1e-3 ? (last.t - queue_.front().t) / span : 0.0;
    const bool   idle = now - last.wall > 0.1;
    const double goal = idle ? last.t : last.t + rate * (now - last.wall - kLag);
    clock_ += rate * dt;
    clock_ += (goal - clock_) * std::min(1.0, dt * 6.0);
    clock_ = std::clamp(clock_, queue_.front().t, last.t);
    if (idle && last.t - clock_ < 1e-3) clock_ = last.t;

    size_t hi = 0;
    while (hi + 1 < queue_.size() && queue_[hi].t < clock_) ++hi;
    const Entry& b = queue_[hi];
    const Entry& a = queue_[hi > 0 ? hi - 1 : 0];
    const double gap = b.t - a.t;
    if (gap <= 0.0 || gap > kMaxGap) return out_ = b.rockets;

    const double u = std::clamp((clock_ - a.t) / gap, 0.0, 1.0);
    out_.clear();
    size_t k = 0;   // both lists are in the same order; rockets only ever drop out
    for (const RocketSnapshot& to : b.rockets) {
        while (k < a.rockets.size() && a.rockets[k].id != to.id) ++k;
        out_.push_back(k < a.rockets.size() ? between(a.rockets[k], to, u) : to);
    }
    return out_;
}

}
