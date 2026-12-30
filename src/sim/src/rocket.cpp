// Copyright 2026 Tyler Wiggins
// SPDX-License-Identifier: Apache-2.0

#include "sim/inc/rocket.hpp"
#include "sim_constants.hpp"
#include "planetary_constants.hpp"
#include "flight-controller-api/fc_api.h"
#include <cmath>
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <string>

/**
 * @brief
 * @param rocket_name name identifier of the rocket
 * @param origin_latitude latitude of which the rocket starts
 * @param origin_longitude longitude of which the rocket starts
 * @param target_latitude lat of which the rocket is planned to land
 * @param target_longitude long of which the rocket is planned to land
 * @param rocket_props property struct defining geometry/characteristics of the rocket
 * @param track_data true if data is to be logged to a csv
 * @param export_interval how often that data should be logged
 * @param export_columns columns to log, empty for all of them
 * @param start_in_orbit true if the rocket starts on the orbit instead of at the origin coordinates
 * @param orbit orbital elements the rocket would start on if the above is true
 * @param start_in_eci true if the rocket starts at eci_position/eci_velocity
 * @param eci_position starting position in ECI (m)
 * @param eci_velocity starting velocity in ECI (m s^-1)
 * @param attitude starting body to ECI quaternion when starting in orbit or ECI
 * @param body_rates starting inertial angular velocity, body frame (rad s^-1), when starting in orbit or ECI
 * @param moon_gravity include the moon's gravity
 * @param sun_gravity include the sun's gravity
 * @param drag include aerodynamic forces
 * @param ephem sun and moon positions, must be loaded if either of the above is true
 * @param imu error model of the rockets INS sensors
 */
Rocket::Rocket(const std::string& rocket_name, double origin_latitude, double origin_longitude, double target_latitude,
               double target_longitude, const RocketProps& rocket_props, bool track_data, double export_interval, const std::vector<std::string>& export_columns,
               bool start_in_orbit, const OrbitElements& orbit, bool start_in_eci, const Vec3& eci_position, const Vec3& eci_velocity,
               const Quat& attitude, const Vec3& body_rates, bool moon_gravity, bool sun_gravity, bool drag, const Ephemeris* ephem,
               const ImuConfig& imu)
    : ins(imu), moon_gravity(moon_gravity), sun_gravity(sun_gravity), ephem(ephem), drag(drag) {
    if (start_in_orbit)    set_start_orbit(orbit, attitude, body_rates, target_latitude, target_longitude);
    else if (start_in_eci) set_start_eci(eci_position, eci_velocity, attitude, body_rates, target_latitude, target_longitude);
    else                set_start(origin_latitude, origin_longitude, target_latitude, target_longitude);
    props = rocket_props;
    name = rocket_name;

    if (track_data) {
        std::filesystem::create_directories("data");
        data_export = std::make_unique<DataExport>("data/" + name + ".csv", export_interval, export_columns);
    }
}

/**
 * @brief constructor
 */
Rocket::~Rocket() {
    // default destructor
}


/**
 * gets the current state of the rocket, mainly used for graphics
 * @return state struct of the rocket
 */
RocketState Rocket::get_state() const {
    RocketState s;
    s.r           = r;
    s.v           = v;
    s.a           = a;
    s.w           = w;
    s.a_grav      = grav_accel;
    s.a_thrust    = thrust_accel;
    s.a_drag      = drag_accel;
    s.q_rocket    = q_rocket;
    s.q_engine    = q_engine;
    s.mass        = m_current;
    s.fuel        = m_fuel_current;
    s.detonation_active = exploded;
    s.collided    = collided;
    return s;
}


//////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// MATH HELPERS
//////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

/**
 * @brief
 * @param latitude_deg latitude input in degrees
 * @param longitude_deg longitude input in degrees
 * @return ecef coordinate vector corresponding to the input coordinates
 */
Vec3 Rocket::lat_lon_to_ecef(double latitude_deg, double longitude_deg) {
    double lat = latitude_deg * M_PI / 180.0;
    double lon = longitude_deg * M_PI / 180.0;
    double alt = topo->SurfaceRadius2D(latitude_deg, longitude_deg);
    return {
        .x = alt * cos(lat) * cos(lon),
        .y = alt * cos(lat) * sin(lon),
        .z = alt * sin(lat)
    };
}

/**
 * nose direction rotated into the ECI frame from an attitude
 * @param q nose direction quaternion
 * @return nose direction vector in ECI
 */
static Vec3 nose_from_quat(const Quat& q) {
    return {
        2.0 * (q.x * q.z + q.w * q.y),
        2.0 * (q.y * q.z - q.w * q.x),
        1.0 - 2.0 * (q.x * q.x + q.y * q.y)
    };
}

/**
 * @return the rocket's nose direction in ECI frame coordinates for an attitude q
 * @param q nose direction quaternion
 */
Vec3 Rocket::nose_direction_eci(const Quat& q) const {
    return nose_from_quat(q);
}

/**
 * angular acceleration in the body frame
 * @param w_i angular velocity of the body in the body frame
 * @param I inertia tensor about the CoM, body frame
 * @param I_inv inverse of I
 * @param net_torque net torque on the body in the body frame
 * @return angular acceleration in the body frame
 */
static Vec3 ang_accel(const Vec3& w_i, const Mat3& I, const Mat3& I_inv, const Vec3& net_torque) {
    return I_inv * (net_torque - w_i.cross(I * w_i));
}

/**
 * calculates time derivative of input quaternion given current orientation
 * @param q 
 * @param w
 * @return
 */
static Quat quat_deriv(const Quat& q, const Vec3& w) {
    Quat omega = {0.0, w.x, w.y, w.z};
    return (q * omega) * 0.5;
}

/**
 * length of the remaining stack from the front tank to the aft end of the active stage
 * @return the body lenght of the rocket (m) not including the nosecone
 */
double Rocket::rocket_body_length() const {
    double length = 0;
    for (int i = active_idx; i < num_stages(); i++) {
        length += props.stages[i].tip_to_end_length;
    }
    return length;
}

/**
 * @brief checks if two rockets hit one another
 * @param subject rocket that potentially got hit
 * @param dt time step 
 * @return if the two capsule hulls colided
 */
bool Rocket::hits(const Rocket& subject, double dt) const {
    if (subject.collision_group != collision_group) return false;

    Vec3 dr = subject.r - r;
    Vec3 dv = subject.v - v;

    // com dist
    double dv2 = dv.dot(dv);
    double t_ca = dv2 > 0 ? std::clamp(dr.dot(dv) / dv2, 0.0, dt) : 0.0;
    Vec3 rel_ca = dr - dv * t_ca;

    // represent each hull as capsule
    double len1 = rocket_body_length() + props.nosecone_length;
    double len2 = subject.rocket_body_length() + subject.props.nosecone_length;
    double R1 = props.max_radius(active_idx);
    double R2 = subject.props.max_radius(subject.active_idx);
    double inset1 = std::min(R1, len1 / 2), inset2 = std::min(R2, len2 / 2);

    Vec3 u1 = nose_from_quat(q_rocket);
    Vec3 u2 = nose_from_quat(subject.q_rocket);
    Vec3 d1 = u1 * (len1 - 2 * inset1);
    Vec3 d2 = u2 * (len2 - 2 * inset2);
    Vec3 dp = u1 * (inset1 - z_cm) - u2 * (inset2 - subject.z_cm) - rel_ca;

    // shortest distance between two segments
    double a = d1.dot(d1), b = d1.dot(d2), c = d1.dot(dp);
    double e = d2.dot(d2), f = d2.dot(dp);
    double denom = a * e - b * b;
    double s1 = denom > 1e-12 * a * e ? std::clamp((b * f - c * e) / denom, 0.0, 1.0) : 0.0;
    double s2 = e > 0 ? std::clamp((b * s1 + f) / e, 0.0, 1.0) : 0.0;
    s1 = a > 0 ? std::clamp((b * s2 - c) / a, 0.0, 1.0) : 0.0;

    return (dp + d1 * s1 - d2 * s2).mag() < R1 + R2;
}

/**
 * checks if the rocket is on the ground
 * @param com_dist_from_gnd the rocket's center of mass's distance from the ground
 * @return if the rocket is touching the ground
 */
bool Rocket::is_rocket_on_ground(double com_dist_from_gnd) {
    double r_norm = r.mag();

    // find rocket length, nose tip to aft end
    double rocket_length = this->rocket_body_length() + props.nosecone_length;

    // if its greater than the length of  the rocket, its not worth checking at all lol
    if (com_dist_from_gnd > rocket_length) {
        return false;
    }
    else {
        // find how high the CoM is from the ground based on the angle between the rockets position in ecef and its orientation
        double cos_angle_to_gnd = r.unit().dot(nose_from_quat(q_rocket));

        // whichever end sits lower touches the ground, and the body radius lifts the CoM when it isnt vertical
        double sin_angle_to_gnd = std::sqrt(std::max(0.0, 1.0 - cos_angle_to_gnd * cos_angle_to_gnd));
        double rocket_height_component = std::max
                (
                z_cm * cos_angle_to_gnd, // OR
                -(rocket_length - z_cm) * cos_angle_to_gnd
                )

                + props.max_radius(active_idx) * sin_angle_to_gnd;
        
        // check if any component along the rocket is touching the ground, 
        if (com_dist_from_gnd < rocket_height_component) {
            Vec3 r_hat = r.unit();
            r = r_hat * (r_norm - com_dist_from_gnd + rocket_height_component);
            return true;
        }
        else {
            return false;
        }
    }
}

/**
 * change in contact point velocity from an impulse J applied there (body frame)
 * @param r_c position of the contact point relative to the center of mass, in the body frame
 * @param J impulse applied at the contact point, in the body frame
 * @param I_inv inverse inertia tensor in the body frame
 * @param m mass of the rocket
 * @return change in velocity of the contact point in the body frame
 */
static Vec3 contact_vel_change(const Vec3& r_c, const Vec3& J, const Mat3& I_inv, double m) {
    Vec3 dw = I_inv * r_c.cross(J);
    return J / m + dw.cross(r_c);
}

/**
 * specific ground dynamics are applied when the rocket is on the ground
 * @param m_end the current mass at the final step of rk4
 * @param dt time step
 * @param t sim time
 */
void Rocket::apply_ground_dynamics(double m_end, double dt, double t) {
    // the ground supplies whatever force keeps the rocket riding along with the surface
    Vec3 w_earth = {0, 0, planet::EARTH.rotation_rate};
    a = w_earth.cross(w_earth.cross(r));

    // find vector components in the body frame
    Quat q_inv = q_rocket.conjugate();
    Vec3 up_body = rotate_by_quat(q_inv, r.unit());
    double cos_angle_to_gnd = up_body.z; // body +z is the nose

    // contact point is the lowest end of the rocket
    Vec3 r_contact_from_cm = {0, 0, cos_angle_to_gnd >= 0.0 ? -z_cm : rocket_body_length() + props.nosecone_length - z_cm};
    double sin_angle_to_gnd = std::sqrt(std::max(0.0, 1.0 - cos_angle_to_gnd * cos_angle_to_gnd));
    if (sin_angle_to_gnd > 0) {
        double R = props.max_radius(active_idx);
        r_contact_from_cm.x = -up_body.x * R / sin_angle_to_gnd;
        r_contact_from_cm.y = -up_body.y * R / sin_angle_to_gnd;
    }

    // velocity of the contact point relative to the ground
    Vec3 w_earth_body = rotate_by_quat(q_inv, w_earth);
    Vec3 v_contact = rotate_by_quat(q_inv, v - surface_velocity_eci(r)) + (w - w_earth_body).cross(r_contact_from_cm);

    // ground pushes when the contact point moves into it
    double v_into_gnd = v_contact.dot(up_body);
    if (v_into_gnd < 0) {
        // too fast
        double impact_speed = v_contact.mag();
        if (!exploded && impact_speed > consts::MAX_IMPACT_SPEED) {
            exploded = true;
            std::printf("CRASH at t = %.2f s: %s hit the ground at %.1f m/s\n", t, name.c_str(), impact_speed);
            std::fflush(stdout);
        }

        Vec3 impulse_body = up_body * (-v_into_gnd / contact_vel_change(r_contact_from_cm, up_body, I_inv, m_end).dot(up_body));

        // friction stops the contact point sliding
        Vec3 v_slip = v_contact + contact_vel_change(r_contact_from_cm, impulse_body, I_inv, m_end);
        v_slip -= up_body * v_slip.dot(up_body);
        if (v_slip.mag() > 1e-9) {
            Vec3 slip_dir = v_slip.unit();
            double friction = std::min(v_slip.mag() / contact_vel_change(r_contact_from_cm, slip_dir, I_inv, m_end).dot(slip_dir),
                                       consts::GROUND_FRICTION_COEFF * impulse_body.mag());
            impulse_body -= slip_dir * friction;
        }

        // the impulse at the contact point changes both the CoM velocity and the spin
        v += rotate_by_quat(q_rocket, impulse_body / m_end);
        w += I_inv * r_contact_from_cm.cross(impulse_body);
    }

    // take away rotational energy modified by some energy loss factor that I lwk made up
    w = w_earth_body + (w - w_earth_body) * exp(-dt / 0.9);
}


//////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// MAIN DYNAMICS LOGIC
//////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

/**
 * returns the current kinematic state
 * @param m_i mass
 * @param r_i position in ECI
 * @param v_i velocity in ECI
 * @param q_i body orientation
 * @param w_i angular velocity, body frame
 * @param props rocket geometry
 * @param t_burn time since the active stage ignition
 * @param t sim time
 * @return acceleration in ECI and torque about the CoM in body frame
 */
KinematicModifier Rocket::kinematic_state(double m_i, const Vec3& r_i, const Vec3& v_i, const Quat& q_i, const Vec3& w_i, const RocketProps& props, double t_burn, double t) {
    KinematicModifier drag = calc_drag_kinematics(r_i, v_i, q_i, w_i, m_i, props);
    KinematicModifier prop = calc_propulsion_kinematics(r_i, v_i, q_i, w_i, m_i, props, t_burn);
    Vec3 grav = calc_gravity_accel(r_i, planet::EARTH.gm, planet::EARTH.j2, planet::EARTH.radius, t);

    KinematicModifier state;
    state.accel = drag.accel + prop.accel + grav + fc_cmd.debug_apply_force / m_i;
    state.torque = drag.torque + prop.torque + calc_rcs_torque();
    return state;
}

/**
 * the most important function for the dynamics calculations. 
 * calculates all dynamics of the rocket using RK4
 * @param current_time simulation time
 */
void Rocket::update_dynamics_6DoF_RK4(double current_time) {
    // rocket mass
    double m = m_current;

    // time step for the simulation
    double dt = consts::TIME_STEP;

    Stage& s = active_stage();

    // propellant burned over the first half and all of the step
    double t_burn = burn_time;
    double fuel_mid = fuel_burned(t_burn, t_burn + dt / 2);
    double fuel_end = fuel_burned(t_burn, t_burn + dt);

    // mass at the start, middle, and end of the step
    double m_mid = m - fuel_mid;
    double m_end = m - fuel_end;

    ///////////////////////////////////////////////////////////////////////////////////////////////
    // RK4 integration                                                                           //
    ///////////////////////////////////////////////////////////////////////////////////////////////

    ////////////////////////////////////
    // k1 terms                       //
    ////////////////////////////////////
    KinematicModifier k1 = kinematic_state(m, r, v, q_rocket, w, props, t_burn, current_time);
    Vec3 k1_r = v;
    Vec3 k1_v = k1.accel;
    Vec3 k1_w = ang_accel(w, I_body, I_inv, k1.torque);
    Quat k1_q = quat_deriv(q_rocket, w);

    ////////////////////////////////////
    // k2 terms                       //
    ////////////////////////////////////
    Vec3 r2 = r + k1_r * (dt / 2);
    Vec3 v2 = v + k1_v * (dt / 2);
    Vec3 w2 = w + k1_w * (dt / 2);
    Quat q2 = q_rocket + k1_q * (dt / 2);
    KinematicModifier k2 = kinematic_state(m_mid, r2, v2, q2, w2, props, t_burn + dt / 2, current_time + dt / 2);
    Vec3 k2_r = v2;
    Vec3 k2_v = k2.accel;
    Vec3 k2_w = ang_accel(w2, I_body, I_inv, k2.torque);
    Quat k2_q = quat_deriv(q2, w2);

    ////////////////////////////////////
    // k3 terms                       //
    ////////////////////////////////////
    Vec3 r3 = r + k2_r * (dt / 2);
    Vec3 v3 = v + k2_v * (dt / 2);
    Vec3 w3 = w + k2_w * (dt / 2);
    Quat q3 = q_rocket + k2_q * (dt / 2);
    KinematicModifier k3 = kinematic_state(m_mid, r3, v3, q3, w3, props, t_burn + dt / 2, current_time + dt / 2);
    Vec3 k3_r = v3;
    Vec3 k3_v = k3.accel;
    Vec3 k3_w = ang_accel(w3, I_body, I_inv, k3.torque);
    Quat k3_q = quat_deriv(q3, w3);

    ////////////////////////////////////
    // k4 terms                       //
    ////////////////////////////////////
    Vec3 r4 = r + k3_r * dt;
    Vec3 v4 = v + k3_v * dt;
    Vec3 w4 = w + k3_w * dt;
    Quat q4 = q_rocket + k3_q * dt;
    KinematicModifier k4 = kinematic_state(m_end, r4, v4, q4, w4, props, t_burn + dt, current_time + dt);
    Vec3 k4_r = v4;
    Vec3 k4_v = k4.accel;
    Vec3 k4_w = ang_accel(w4, I_body, I_inv, k4.torque);
    Quat k4_q = quat_deriv(q4, w4);

    ////////////////////////////////////
    // Rk4 formula
    ////////////////////////////////////
    Vec3 delta_r = (k1_r + k2_r*2 + k3_r*2 + k4_r) * (dt / 6);
    Vec3 delta_v = (k1_v + k2_v*2 + k3_v*2 + k4_v) * (dt / 6);
    Vec3 delta_w = (k1_w + k2_w*2 + k3_w*2 + k4_w) * (dt / 6);
    Quat delta_q = (k1_q + k2_q*2 + k3_q*2 + k4_q) * (dt / 6);

    // apply changes to rocket
    if (consts::DOP853) {
        update_dynamics_3DoF_DOP853(current_time);
    }
    else {
        r += delta_r;
        v += delta_v;
    }
    w += delta_w;
    q_rocket += delta_q;

    // renormalize attitude quaternion
    double qnorm = q_rocket.norm();
    q_rocket.w /= qnorm;
    q_rocket.x /= qnorm;
    q_rocket.y /= qnorm;
    q_rocket.z /= qnorm;

    // burn off fuel
    if (throttle > 0) {
        s.m_fuel = std::max(0.0, s.m_fuel - fuel_end);
        burn_time += dt;
        if (burn_time >= s.thrust_curve.end_time() || s.m_fuel <= 0) {
            throttle = 0;
            engine_locked = true;
        }
    }

    // final time at new position
    double t_end = current_time + dt;

    // find altitude above the earth
    double surface_r = topo->SurfaceRadius3D(eci_to_ecef(r, t_end));
    altitude = r.mag() - surface_r;

    // determine if rocket is on the ground, then calculate its altitude based on that
    bool on_ground = is_rocket_on_ground(altitude);
    altitude = r.mag() - surface_r; // the ground contact may have moved the rocket

    // gravity, drag, and thrust at new position
    Vec3 g_end = calc_gravity_accel(r, planet::EARTH.gm, planet::EARTH.j2, planet::EARTH.radius, t_end);
    KinematicModifier drag_end = calc_drag_kinematics(r, v, q_rocket, w, m_end, props);
    KinematicModifier prop_end = calc_propulsion_kinematics(r, v, q_rocket, w, m_end, props, burn_time);

    // update acceleration of the body as consistent with RK4
    if (on_ground) {
        // apply dynamics to body but special because its touching the ground
        apply_ground_dynamics(m_end, dt, t_end);
    }
    else {
        // calculate RK4 total acceleration vector
        a = g_end + drag_end.accel + prop_end.accel + fc_cmd.debug_apply_force / m_end;
    }

    // accelerometer measures everything except gravity, in the body frame
    a_spec = rotate_by_quat(q_rocket.conjugate(), a - g_end);

    // log the end-of-step state if this rocket is tracking data
    last_export = {t_end, m_end, m_fuel_current - fuel_end, on_ground, drag_end.torque, prop_end.torque, true, false};
    if (data_export && data_export->due(t_end)) {
        export_state(t_end, last_export.m, last_export.m_fuel, on_ground, last_export.M_aero, last_export.M_thrust);
        last_export.written = true;
    }
}

void Rocket::export_now() {
    if (data_export && last_export.valid && !last_export.written) {
        export_state(last_export.t, last_export.m, last_export.m_fuel, last_export.on_ground, last_export.M_aero, last_export.M_thrust);
        last_export.written = true;
    }
}

void Rocket::export_state(double t, double m, double m_fuel, bool on_ground, const Vec3& M_aero, const Vec3& M_thrust) {
    DataExport& d = *data_export;
    const Stage& s = active_stage();

    d.add("t", t);
    d.add("r", r);
    d.add("v", v);
    d.add("a", a);
    d.add("q", q_rocket);
    d.add("w", w);
    d.add("m", m);
    d.add("m_fuel", m_fuel);
    d.add("thrust", thrust_accel.mag() * m);
    d.add("g", grav_accel);
    d.add("drag", drag_accel);
    d.add("thrust_a", thrust_accel);
    d.add("a_spec_", a_spec);
    d.add("altitude", altitude);
    d.add("mach", mach);
    d.add("dyn_pressure", dyn_pressure);
    d.add("aoa", aoa);
    d.add("z_cm", z_cm);
    d.add("z_cp", z_cp);
    d.add("stage", active_idx);
    d.add("m_fuel_stage", s.m_fuel);

    Vec3 up = eci_to_ecef(r, t).unit();
    d.add("lat_deg", std::asin(std::clamp(up.z, -1.0, 1.0)) * consts::RAD_TO_DEG);
    d.add("lon_deg", std::atan2(up.y, up.x) * consts::RAD_TO_DEG);
    d.add("on_ground", on_ground);
    d.add("exploded", exploded);

    d.add("airspeed", airspeed);
    d.add("air_density", air_density);
    d.add("air_pressure", air_pressure);
    d.add("speed_of_sound", speed_of_sound);
    d.add("mu", mu);
    d.add("Re", Re);
    d.add("C_N", C_N);
    d.add("C_A", C_A);

    d.add("M_aero_", M_aero);
    d.add("M_thrust_", M_thrust);
    d.add("M_rcs_", calc_rcs_torque());

    d.add("Ixx", I_body.m[0][0]);
    d.add("Iyy", I_body.m[1][1]);
    d.add("Izz", I_body.m[2][2]);
    d.add("Ixy", -I_body.m[0][1]);
    d.add("Ixz", -I_body.m[0][2]);
    d.add("Iyz", -I_body.m[1][2]);

    // engine
    d.add("throttle", throttle);
    d.add("burn_time", burn_time);
    d.add("engine_locked", engine_locked);
    d.add("gimbal_", q_engine);

    d.add("imu_a", fc_sens.a_spec);
    d.add("imu_w", fc_sens.w);
    d.add("imu_g", fc_sens.g);
    d.add("gimbal_cmd_", fc_cmd.gimbal);
    d.add("rcs_on", rcs_active);
    d.add("M_rcs_cmd_", fc_cmd.debug_rcs_moment);
    d.add("F_debug_", fc_cmd.debug_apply_force);

    int N = 0;
    for (const Stage& st : props.stages) N = std::max(N, st.fins.N);
    d.add("delta", s.fins.delta.data(), N);
    d.add("delta_cmd", fc_cmd.fin_delta, N);

    d.end_row();
}

/**
 * @brief updates the fuel mass based on the current rocket states
 */
void Rocket::update_mass() {
    // dry structure and propellant are tracked separately so the CoM migrates as the tanks drain
    double M = 0, M_f = 0, m_cm = 0, base = 0;
    for (int i = active_idx; i < num_stages(); i++) {
        const Stage& st = props.stages[i];
        M += st.m_dry + st.m_fuel;
        M_f += st.m_fuel;
        m_cm += st.m_dry * (base + st.tip_to_end_length - st.dry_CoM())
              + st.m_fuel * (base + st.tip_to_end_length - st.fuel_CoM());
        if (st.fins.m > 0) {
            M += st.fins.m;
            m_cm += st.fins.m * (base + st.tip_to_end_length - st.fins.chord_point(0.5));
        }
        base += st.tip_to_end_length;
    }

    // the nosecone
    double m_nose = props.nosecone_mass;
    double z_nose = base + props.nosecone_length - props.nosecone_com_distance;
    M += m_nose;
    m_cm += m_nose * z_nose;

    m_current = M;
    m_fuel_current = M_f;
    z_cm = m_cm / M;

    // also adjust moment using assumption that the structure and the propellant column are each uniform solids
    double I_trans = 0, I_axial = 0;
    base = 0;
    for (int i = active_idx; i < num_stages(); i++) {
        const Stage& st = props.stages[i];
        const Geometry& g = st.geometry;
        double L = st.tip_to_end_length, L_f = st.fuel_length * st.fuel_fill();
        double d_dry = (base + L - st.dry_CoM()) - z_cm;
        double d_fuel = (base + L - st.fuel_CoM()) - z_cm;
        I_trans += st.m_dry * (g.transverse_inertia(L) + d_dry * d_dry);
        I_trans += st.m_fuel * (g.transverse_inertia(L_f) + d_fuel * d_fuel);
        I_axial += (st.m_dry + st.m_fuel) * g.axial_inertia();
        if (st.fins.m > 0) {
            double d_fins = (base + L - st.fins.chord_point(0.5)) - z_cm;
            I_trans += st.fins.m * (st.fins.transverse_inertia(g.radius) + d_fins * d_fins);
            I_axial += st.fins.m * st.fins.axial_inertia(g.radius);
        }
        base += L;
    }

    // nosecone is treated as a thin conical shell
    double R2 = props.stages.back().geometry.radius * props.stages.back().geometry.radius;
    double h = props.nosecone_length, d_nose = z_nose - z_cm;
    I_trans += m_nose * (R2 / 4.0 + h * h / 18.0) + m_nose * d_nose * d_nose;
    I_axial += 0.5 * R2 * m_nose;

    if (props.fixed_inertia) {
        I_body = props.inertia;
    } else {
        I_body = {};
        I_body.m[0][0] = I_body.m[1][1] = I_trans;
        I_body.m[2][2] = I_axial;
    }
    I_inv = I_body.inverse();
}

/**
 * sets the starting position of the rocket on the earth with coordinates
 * @param origin_latitude 
 * @param origin_longitude
 * @param target_latitude
 * @param target_longitude
 */
void Rocket::set_start(double origin_latitude, double origin_longitude, double target_latitude, double target_longitude) {
    Vec3 origin_pos = lat_lon_to_ecef(origin_latitude, origin_longitude);

    // set the position of the rocket to that asolute position
    start_state.origin_r_eci = origin_pos;
    set_pos(origin_pos);

    // pad rotates with the earth
    v = surface_velocity_eci(origin_pos);

    // set target position
    start_state.target_r_ecef = lat_lon_to_ecef(target_latitude, target_longitude);

    // determine the necessary orientation to achive normal "up" position from surface
    double lat = origin_latitude * M_PI / 180.0;
    double lon = origin_longitude * M_PI / 180.0;
    Vec3 unit_vec_from_center = {
        .x = cos(lat) * cos(lon),
        .y = cos(lat) * sin(lon),
        .z = sin(lat)
    };
    Vec3 up = {0, 0, 1}; // since +z is up
    Vec3 rotation_axis = up.cross(unit_vec_from_center);
    double axis_norm = rotation_axis.mag();
    Vec3 rot_axis_u = axis_norm > 1e-12 ? rotation_axis / axis_norm : Vec3{1, 0, 0}; 

    double half_theta = acos(sin(lat)) / 2;
    Quat q = {
        .w = cos(half_theta),
        .x = sin(half_theta) * rot_axis_u.x,
        .y = sin(half_theta) * rot_axis_u.y,
        .z = sin(half_theta) * rot_axis_u.z
    };
    
    // set the oritnetaion of the rocket to normal the surface
    set_orientation(q);
    start_state.origin_q_eci = q;

    // sitting on the pad
    Vec3 w_earth = {0, 0, planet::EARTH.rotation_rate};
    w = rotate_by_quat(q.conjugate(), w_earth);
    a = w_earth.cross(w_earth.cross(origin_pos));
    a_spec = rotate_by_quat(q.conjugate(), a - calc_gravity_accel(origin_pos, planet::EARTH.gm, planet::EARTH.j2, planet::EARTH.radius, 0.0));
}

/**
 * sets the starting position, velocity, and attitude of the rocket from orbital elements
 * @param orbit classical orbital elements the rocket starts on
 * @param attitude body to ECI quaternion
 * @param body_rates inertial angular velocity, body frame (rad s^-1)
 * @param target_latitude
 * @param target_longitude
 */
void Rocket::set_start_orbit(const OrbitElements& orbit, const Quat& attitude, const Vec3& body_rates, double target_latitude, double target_longitude) {
    double sma = orbit.semi_major_axis * consts::KM_TO_M;
    double e   = orbit.eccentricity;
    double nu  = orbit.true_anomaly * consts::DEG_TO_RAD;

    // in perifocal frame
    double p = sma * (1.0 - e * e);
    double r_pf = p / (1.0 + e * cos(nu));
    double v_pf = sqrt(planet::EARTH.gm / p);
    Vec3 r_perifocal = {r_pf * cos(nu), r_pf * sin(nu), 0};
    Vec3 v_perifocal = {-v_pf * sin(nu), v_pf * (e + cos(nu)), 0};

    // perifocal to ECI
    auto axis_quat = [](double angle_deg, const Vec3& axis) {
        double half = angle_deg * consts::DEG_TO_RAD / 2;
        return Quat{cos(half), sin(half) * axis.x, sin(half) * axis.y, sin(half) * axis.z};
    };
    Quat q_pf_to_eci = axis_quat(orbit.raan, {0, 0, 1}) * axis_quat(orbit.inclination, {1, 0, 0}) * axis_quat(orbit.arg_periapsis, {0, 0, 1});

    set_start_eci(rotate_by_quat(q_pf_to_eci, r_perifocal), rotate_by_quat(q_pf_to_eci, v_perifocal), attitude, body_rates, target_latitude, target_longitude);
}

/**
 * sets the starting position, velocity, and attitude of the rocket from an ECI state
 * @param r_eci starting position in ECI (m)
 * @param v_eci starting inertial velocity in ECI (m s^-1)
 * @param attitude body to ECI quaternion
 * @param body_rates inertial angular velocity, body frame (rad s^-1)
 * @param target_latitude
 * @param target_longitude
 */
void Rocket::set_start_eci(const Vec3& r_eci, const Vec3& v_eci, const Quat& attitude, const Vec3& body_rates, double target_latitude, double target_longitude) {
    set_pos(r_eci);
    v = v_eci;
    start_state.origin_r_eci = r;

    // set target position
    start_state.target_r_ecef = lat_lon_to_ecef(target_latitude, target_longitude);

    set_orientation(attitude);
    start_state.origin_q_eci = attitude;

    w = body_rates;
    a = calc_gravity_accel(r, planet::EARTH.gm, planet::EARTH.j2, planet::EARTH.radius, 0.0);
    a_spec = {0, 0, 0};
}
