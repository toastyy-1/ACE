#pragma once

#include "flight_log.hpp"
#include "render_backend.hpp"
#include "view.hpp"
#include <vector>

namespace renderer {

// One frame of the world, handed to everything that draws into it.
struct Scene {
    RenderBackend& backend;
    ViewSpace view;
    RCamera   cam;
    const std::vector<RocketSnapshot>& rockets;   // ECEF
    const FlightLog& log;
    int primary = 0;                              // index into rockets

    // Size factor that keeps a mark at `p` constant on screen (km at 60 deg fov).
    float Range(const RVec3& p) const {
        return rmath::length(rmath::sub(p, cam.position)) * std::tan(cam.fovy * 0.00872665f) * 1.7320508f;
    }

    /**
     * @brief whether the Earth hides a point from the camera
     * @param p the point, view space (km)
     */
    bool BehindEarth(const RVec3& p) const {
        const Vec3 c = view.km({ 0, 0, 0 });
        const Vec3 e = { cam.position.x, cam.position.y, cam.position.z };
        const Vec3 d = Vec3{ p.x, p.y, p.z } - e;
        const double len2 = d.dot(d);
        if (len2 < 1e-12) return false;
        const double u = std::fmin(1.0, std::fmax(0.0, (c - e).dot(d) / len2));
        return (e + d * u - c).mag() < planet::EARTH.radius_km() * 0.998;   // the near surface still counts as visible
    }
};

}
