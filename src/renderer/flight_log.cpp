#include "flight_log.hpp"
#include "text.hpp"
#include "view.hpp"
#include <algorithm>
#include <cmath>

namespace renderer {

namespace {

// One letter per 7.5 deg of latitude, south pole to north pole.
const char* kGreek[24] = { "α","β","γ","δ","ε","ζ","η","θ","ι","κ","λ","μ",
                           "ν","ξ","ο","π","ρ","σ","τ","υ","φ","χ","ψ","ω" };

constexpr size_t kMaxProfile = 1000;
constexpr double kAirTop     = 120e3;   // m, no Mach number or dynamic pressure above

} // namespace

FlightRecord& FlightLog::open(const RocketSnapshot& s) {
    auto [it, fresh] = records_.try_emplace(s.id);
    FlightRecord& f = it->second;
    if (!fresh) return f;

    const Vec3   o   = s.start.origin_r_eci;
    const double lat = std::asin(std::clamp(o.z / std::max(o.mag(), 1.0), -1.0, 1.0)) * consts::RAD_TO_DEG;
    const int    b   = std::clamp((int)std::floor((lat + 90.0) / 7.5), 0, 23);
    f.label       = kGreek[b] + std::to_string(++band_count_[b]);
    f.from_ground = altitudeOf(o) < 1000.0;
    f.lifted      = !f.from_ground;
    f.pad_length  = s.length + s.nose_length;
    f.pad_radius  = s.radius;
    f.stage       = s.active_stage;
    f.fuel_full   = s.fuel;
    return f;
}

const FlightRecord& FlightLog::Of(const RocketSnapshot& s) const {
    static const FlightRecord none;
    auto it = records_.find(s.id);
    return it == records_.end() ? none : it->second;
}

void FlightLog::Update(const std::vector<RocketSnapshot>& states, double now, double dt) {
    for (const RocketSnapshot& s : states) {
        FlightRecord& f = open(s);
        auto event = [&](double t, const char* text) { f.events.push_back({ t, text }); };

        if (s.exploded && f.exploded_at < 0.0) {
            f.exploded_at = now;
            event(s.t, s.collided ? "COLLISION" : "VEHICLE LOST");
        }
        if (s.active_stage != f.stage) {
            event(s.t, fmt("STAGE %d SEP", f.stage + 1));
            f.stage      = s.active_stage;
            f.fuel_full  = s.fuel;
            f.peak_force = 0;
            f.burning    = false;
        }

        const double force = s.a_thrust.mag() * s.mass;
        const bool   burn  = !s.exploded && s.throttle > 0.0 && force > 1e-3;
        f.peak_force = std::max(f.peak_force, force);
        const float level = burn ? 0.3f + 0.7f * (float)(force / f.peak_force) : 0.0f;
        f.thrust += (level - f.thrust) * (float)(1.0 - std::exp(-dt * 12.0));
        if (burn != f.burning) event(s.t, fmt(burn ? "STAGE %d IGNITION" : "STAGE %d CUTOFF", s.active_stage + 1));
        f.burning = burn;
        if (s.exploded) continue;

        const double alt    = altitudeOf(s.r);
        const Vec3   up     = s.r.unit();
        const Vec3   air    = airVelocity(s);
        const double vspeed = air.dot(up);

        f.mach = f.q = 0;
        if (alt < kAirTop) {
            double rho, p, sound, mu;
            atmosphere(std::max(alt, 0.0), rho, p, sound, mu);
            f.q    = 0.5 * rho * air.dot(air);
            f.mach = sound > 0.0 ? air.mag() / sound : 0.0;
        }

        if (f.from_ground && !f.lifted && vspeed > 1.0) {
            f.lifted = true;
            event(s.t, "LIFTOFF");
        }
        if (!f.lifted || !f.from_ground) continue;

        if (!f.past_mach1 && f.mach >= 1.0) { f.past_mach1 = true; event(s.t, "MACH 1"); }
        if (!f.past_max_q) {
            if (f.q > f.max_q) { f.max_q = f.q; f.max_q_t = s.t; }
            else if (f.q < 0.9 * f.max_q && f.max_q > 5e3) {
                f.past_max_q = true;
                event(f.max_q_t, fmt("MAX Q %.0f KPA", f.max_q / 1e3));
            }
        }
        if (!f.past_apogee && !burn && vspeed < 0.0 && alt > 1000.0) {
            f.past_apogee = true;
            event(s.t, fmt("APOGEE %.1f KM", alt * consts::M_TO_KM));
        }
        if (f.past_apogee && !f.down && alt < f.pad_length && std::fabs(vspeed) < 1.0) {
            f.down = true;
            event(s.t, "ON THE GROUND");
        }

        // Points are spaced by how far they move the curve; a full profile is thinned.
        const Vec3 o = s.start.origin_r_eci;
        const ProfilePoint p = { (float)(std::atan2(o.cross(s.r).mag(), o.dot(s.r)) * planet::EARTH.radius_km()),
                                 (float)(alt * consts::M_TO_KM) };
        if (f.profile.empty() ||
            std::hypot(p.range_km - f.profile.back().range_km, p.alt_km - f.profile.back().alt_km) >
                0.02f + 0.004f * std::hypot(p.range_km, p.alt_km))
            f.profile.push_back(p);
        if (f.profile.size() > kMaxProfile) {
            size_t k = 0;
            for (size_t i = 0; i < f.profile.size(); i += 2) f.profile[k++] = f.profile[i];
            f.profile.resize(k);
        }
    }
}

}
