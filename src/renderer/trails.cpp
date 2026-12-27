#include "trails.hpp"
#include <algorithm>
#include <cmath>

namespace renderer {

namespace {

constexpr size_t kMaxPoints    = 8000;     // per rocket; older flight is thinned past this
constexpr size_t kVertexBudget = 900000;   // per frame, every trail together

} // namespace

void Trails::Update(const std::vector<RocketSnapshot>& states) {
    for (const RocketSnapshot& s : states) {
        if (s.exploded) continue;   // now a wreck on a clock of its own
        Trail& tr = trails_[s.id];
        const bool burn = s.throttle > 0.0;
        if (tr.pts.empty()) { tr.pts.push_back({ s.r, burn }); tr.last = s; continue; }

        // A few points per second of flight, on a Hermite curve through both ends.
        const RocketSnapshot& a = tr.last;
        const double spacing = std::clamp(airVelocity(s).mag() * 0.3, 5.0, 10000.0);
        const double gap = (s.r - tr.pts.back().p).mag();
        if (gap < spacing) continue;

        const double dt = s.t - a.t;
        const Vec3 r0 = ecef_to_eci(a.r, a.t), v0 = ecef_to_eci(a.v, a.t) * dt;
        const Vec3 r1 = ecef_to_eci(s.r, s.t), v1 = ecef_to_eci(s.v, s.t) * dt;
        const int steps = (int)std::min(std::ceil(gap / spacing), 1000.0);
        for (int k = 1; k <= steps; ++k) {
            const double u = (double)k / steps, u2 = u * u, u3 = u2 * u;
            const Vec3 p = r0 * (2*u3 - 3*u2 + 1) + v0 * (u3 - 2*u2 + u) + r1 * (3*u2 - 2*u3) + v1 * (u3 - u2);
            tr.pts.push_back({ eci_to_ecef(p, a.t + u * dt), burn });
        }
        tr.last = s;

        if (tr.pts.size() > kMaxPoints) {   // keep the whole flight: drop every other point of the older half
            const size_t half = tr.pts.size() / 2;
            size_t k = 0;
            for (size_t i = 0; i < tr.pts.size(); ++i)
                if (i >= half || i % 2 == 0) tr.pts[k++] = tr.pts[i];
            tr.pts.resize(k);
        }
    }
}

void Trails::Draw(const Scene& s) {
    size_t total = 0;
    for (const auto& [id, tr] : trails_) total += tr.pts.size();
    const size_t stride = std::max<size_t>(1, (total * 2 + kVertexBudget - 1) / kVertexBudget);

    lines_.clear();
    auto draw = [&](const Trail& tr, const RocketSnapshot* live, bool primary) {
        RVec3 prev = s.view.at(tr.pts.front().p);
        auto to = [&](const Vec3& p, bool burn) {
            const RColor c = !primary ? kGray : (burn ? kWhite : kSkyBlue);
            const RVec3 cur = s.view.at(p);
            lines_.push_back({ prev, c });
            lines_.push_back({ cur, c });
            prev = cur;
        };
        for (size_t k = stride; k < tr.pts.size(); k += stride) to(tr.pts[k].p, tr.pts[k].burn);
        if ((tr.pts.size() - 1) % stride) to(tr.pts.back().p, tr.pts.back().burn);
        if (live) to(live->r, live->throttle > 0.0);
    };
    for (const auto& [id, tr] : trails_) {
        if (tr.pts.empty()) continue;
        const RocketSnapshot* live = nullptr;
        for (const RocketSnapshot& r : s.rockets) if (r.id == id) live = &r;
        draw(tr, live, live && live == &s.rockets[s.primary]);
    }
    s.backend.DrawLines(lines_.data(), lines_.size(), 2.0f);
}

}
