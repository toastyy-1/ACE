#pragma once

#include "rmath.hpp"
#include "sim_bridge.hpp"
#include "../sim_constants.hpp"
#include "../types.hpp"
#include <cmath>

// The renderer's frames. The scene is drawn earth-fixed (ECEF), in km, shifted so
// the selected rocket sits at the origin and turned so north is +Y.

namespace renderer {

/**
 * @brief carries a rocket's ECI state into the earth-fixed frame at its own time
 * @param s snapshot in ECI
 * @return the same snapshot with every vector and the attitude in ECEF (v stays inertial)
 */
inline RocketSnapshot toEcef(RocketSnapshot s) {
    const double half = 0.5 * planet::EARTH.rotation_rate * s.t;
    for (Vec3* v : { &s.r, &s.v, &s.a, &s.a_grav, &s.a_thrust, &s.a_drag }) *v = eci_to_ecef(*v, s.t);
    s.q_rocket = Quat{ std::cos(half), 0.0, 0.0, -std::sin(half) } * s.q_rocket;
    return s;
}

// Velocity relative to the turning Earth, and so to the air (ECEF in, ECEF out).
inline Vec3 airVelocity(const RocketSnapshot& s) { return s.v - surface_velocity_eci(s.r); }

inline double altitudeOf(const Vec3& ecef) { return ecef.mag() - planet::EARTH.radius; }

inline RVec3 toF(const Vec3& v) { return { (float)v.x, (float)v.y, (float)v.z }; }

// ECEF metres to view km. Differencing in double before narrowing keeps the scene
// free of float jitter at planet scale. Must match rmath::viewBasis.
struct ViewSpace {
    Vec3 origin{};   // ECEF (m)

    static Vec3 turn(const Vec3& v) { return { v.x, v.z, -v.y }; }
    Vec3  km(const Vec3& ecef) const { return turn(ecef - origin) * consts::M_TO_KM; }
    RVec3 at(const Vec3& ecef) const { return toF(km(ecef)); }
    static RVec3 dir(const Vec3& ecef) {
        double n = ecef.mag();
        return n < 1e-12 ? RVec3{ 0, 0, 0 } : toF(turn(ecef / n));
    }
};

}
