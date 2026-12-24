#include "rocket_frame.hpp"
#include <algorithm>
#include <cmath>

namespace renderer {

double bellLength(const RocketSnapshot& st) {
    return 3.0 * (st.stack.empty() ? st.radius : st.stack.front().geometry.radius);
}

RocketFrame makeRocketFrame(const RocketSnapshot& st, const ViewSpace& view, float thrust, double det_time, double now) {
    const Quat& qr = st.q_rocket;
    const Quat& qe = st.q_engine;
    const Vec3 nose = rotate_by_quat(qr, { 0, 0, 1 });
    const Vec3 push = rotate_by_quat(qr, rotate_by_quat(qe, { 0, 0, 1 }));
    const double pivot = st.cm_dist - st.engine_dist;   // gimbal point along the body from the CoM (m)

    RocketFrame f{};
    f.dims = { st.length, st.cm_dist, st.radius, st.engine_dist, st.nose_length, bellLength(st), {} };
    for (const StageShape& s : st.stack) {
        const HullSection::Kind k = s.geometry.shape == Shape::Cone   ? HullSection::Cone
                                  : s.geometry.shape == Shape::Sphere ? HullSection::Sphere
                                                                      : HullSection::Cylinder;
        f.dims.sections.push_back({ k, s.geometry.radius, s.length,
                                    { s.fins.count, s.fins.root_chord, s.fins.tip_chord, s.fins.span, s.fins.sweep,
                                      s.fins.thickness, s.fins.distance, s.fins.cant } });
    }

    f.hull = rmath::mul(rmath::translate(view.at(st.r)),
             rmath::mul(rmath::viewBasis((float)consts::M_TO_KM), rmath::fromQuat(qr.w, qr.x, qr.y, qr.z)));
    f.bell = rmath::mul(f.hull, rmath::mul(rmath::translate({ 0, 0, (float)pivot }), rmath::fromQuat(qe.w, qe.x, qe.y, qe.z)));
    f.has_engine = st.has_engine;

    const float t = (float)now;
    f.time   = t;
    f.firing = thrust > 0.02f;
    f.thrust = thrust;
    f.flick  = 0.82f + 0.12f * std::sin(t * 46.0f) + 0.06f * std::sin(t * 71.0f + 1.7f);

    // Air density (8 km scale height) shapes the plume; with airspeed it gives the heating glow.
    const Vec3 air = airVelocity(st);
    f.air     = (float)std::exp(-std::max(altitudeOf(st.r), 0.0) / 8000.0);
    f.heating = (float)std::clamp((f.air * air.dot(air) - 2.0e4) / 4.0e5, 0.0, 1.0);
    f.vel_dir = ViewSpace::dir(air);
    f.nozzle  = view.at(st.r + nose * pivot - push * f.dims.bell_length);
    f.exhaust_dir = ViewSpace::dir(-push);
    f.up      = ViewSpace::dir(st.r);

    f.center   = view.at(st.r);
    f.exploded = det_time >= 0.0;
    f.det_time = (float)std::max(0.0, det_time);
    return f;
}

}
