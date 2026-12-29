// Copyright 2026 Tyler Wiggins
// SPDX-License-Identifier: Apache-2.0

/**
 * handles all dynamic systems for rocket.cpp that involve control systems
 */

 #include "sim/inc/rocket.hpp"
 #include <algorithm>



/**
 * hands the sensors to whatever thing implements fc_api.h and applies what it asked for
 * @param current_time current simulation time at a given iteration
 */
void Rocket::update_flight_controller(double current_time) {
    if (!fc_api.update || exploded) return; // no controller
    if (pending_cutoff) { throttle = 0.0; pending_cutoff = false; } // process engine sub step cutoff

    fc_sim_connector::begin(this);

    // hand over the rockets spec and let the controller set itself up
    if (!fc_started) {
        fc_stages.clear();
        fc_stages.reserve(props.stages.size());
        for (const Stage& s : props.stages) {
            fc_stage fs{};
            fs.id                      = static_cast<int>(s.id);
            fs.m_dry                   = s.m_dry + s.fins.m;
            fs.m_fuel                  = s.m_fuel_full;
            fs.isp                     = s.exhaust_velocity() / consts::g0;
            fs.isp_sea_level           = 0.0;
            fs.tip_to_end_length       = s.tip_to_end_length;
            fs.CoM_dist                = s.full_CoM();
            fs.fuel_CoM_dist           = s.fuel_CoM_dist;
            fs.fuel_length             = s.fuel_length;
            fs.max_thrust              = s.thrust_curve.peak_thrust();
            fs.engine_distance         = s.engine_distance;
            fs.engine_gimbal_range_deg = s.engine_gimball_range;
            fs.rcs_max_moment          = s.rcs_max_capable_moment;
            fs.fins.N                  = s.fins.N;
            fs.fins.c_r                = s.fins.c_r;
            fs.fins.c_t                = s.fins.c_t;
            fs.fins.s                  = s.fins.s;
            fs.fins.x_t                = s.fins.x_t;
            fs.fins.x_f                = s.fins.x_f;
            fs.fins.delta_0            = s.fins.delta_0;
            fs.fins.delta_max          = s.fins.delta_max;
            fs.fins.delta_dot_max      = s.fins.delta_dot_max;
            fc_stages.push_back(fs);
        }

        fc_veh = std::make_unique<fc_vehicle>();
        fc_veh->radius                = props.max_radius();
        fc_veh->nosecone_length       = props.nosecone_length;
        fc_veh->nosecone_mass         = props.nosecone_mass;
        fc_veh->nosecone_com_distance = props.nosecone_com_distance;
        fc_veh->num_stages            = static_cast<int>(fc_stages.size());
        fc_veh->stages                = fc_stages.data();
        fc_veh->r_origin_eci          = start_state.origin_r_eci;
        fc_veh->q_origin_eci          = start_state.origin_q_eci;
        fc_veh->r_target_ecef         = start_state.target_r_ecef;
        fc_veh->time_step             = consts::TIME_STEP;
        name.copy(fc_veh->name, FC_MAX_NAME - 1);
        target_vehicle.copy(fc_veh->target_vehicle, FC_MAX_NAME - 1);

        fc = fc_sim_connector::State(fc_api.init(fc_veh.get()), {fc_api.free});
        fc_cmd = {};
        fc_cmd.gimbal = {1, 0, 0, 0};
        fc_started = true;
        fc_last_time = current_time;
    }

    // sample the sensors
    fc_sens.t      = current_time;
    fc_sens.dt     = current_time - fc_last_time;
    fc_sens.a_spec = ins.read_acc(a_spec);
    fc_sens.w      = ins.read_gyr(w);
    fc_sens.g      = INS::gravity_eci(r);
    fc_last_time   = current_time;

    // one shot commands are cleared every step, persistent ones keep their state
    fc_cmd.light    = 0;
    fc_cmd.cutoff   = 0;
    fc_cmd.separate = 0;
    fc_cmd.launch_abort = 0;
    fc_cmd.cutoff_fraction = 0.0;

    fc_api.update(fc.get(), &fc_sens, &fc_cmd);

    fc_sim_connector::end();
}

/**
 * @brief apply a step's worth of buffered commands
 */
void Rocket::apply_fc_commands() {
    if (!fc_started || exploded) return; // no controller

    // a nonzero cutoff_fraction burns that much of this step before the cutoff
    if (fc_cmd.cutoff) {
        if (fc_cmd.cutoff_fraction > 0.0) command_final_burn_fraction(fc_cmd.cutoff_fraction);
        else                              cutoff_engine();
    }

    if (fc_cmd.separate) advance_stage(); // clears the engine lock for the fresh stage
    if (fc_cmd.light)    light_engine();
    if (fc_cmd.launch_abort) activate_detonation();

    set_engine_orientation(fc_cmd.gimbal);
    set_fin_deflection(fc_cmd.fin_delta);

    if (fc_cmd.debug_rcs_on) {
        rcs_on();
    }
    else {
        rcs_off();
    }
}

/**
 * @brief advances the rocket's stage to the next in the stack
 * @return if successful, return true
 */
bool Rocket::advance_stage() {
    if (active_idx + 1 < num_stages()) {
        update_mass();
        double z_cm_old = z_cm - active_stage().tip_to_end_length; // measured from the next stage's aft edge
        active_idx++;
        update_mass();
        Vec3 shift_body = {0, 0, z_cm - z_cm_old};
        r += rotate_by_quat(q_rocket, shift_body);
        v += rotate_by_quat(q_rocket, w.cross(shift_body));

        engine_locked = false; // fresh stage
        pending_cutoff = false;
        throttle = 0.0;
        burn_time = 0.0;
        return true;
    }
    return false;
}

/**
 * @brief control lighting the engine on the current active stage
 */
void Rocket::light_engine() {
    if (engine_locked) return; // motor was cut off and cannot be relit on this stage
    if (throttle > 0) return; // alr bruning
    if (active_stage().m_fuel > 0) {
        throttle = 1.0;
        burn_time = 0.0;
    }
}

/**
 * @brief permanently terminates thrust on the active stage, kills motor real dead
 */
void Rocket::cutoff_engine() {
    throttle = 0;
    engine_locked = true;
}

/**
 * burns a fraction of a full steps worth of thrust this step, then cuts off next step
 * TREAT THIS LIKE A DEV FEATURE -- this type of thing isnt real irl so kind of ignore it
 * when analysing the program to learn about guidance shit. this is only to make the rocket
 * fc think that time is infinitely coarse instead of whatever TIME_STEP is (I hope ts makes sense)
 * @param fraction the fraction [0,1] of a step the rocket should burn for
 */
void Rocket::command_final_burn_fraction(double fraction) {
    if (engine_locked) return;
    fraction = std::clamp(fraction, 0.0, 1.0);
    throttle *= fraction;  // scales the thrust curve
    engine_locked = true;  // no relight
    pending_cutoff = true; // thrust zeroed at the start of the next step
}

/**
 * the moment the RCS system applies to the center of mass of the rocket body, as commanded by the FC
 * if the commanded moment is greater than possible by the RCS system it will just max out the moments
 * @return rcs moment about the CoM in body frame
 */
Vec3 Rocket::calc_rcs_torque() const {
    if (!rcs_active) return {0, 0, 0};

    // cap moments
    const Vec3& m = fc_cmd.debug_rcs_moment;
    const Vec3& max = active_stage().rcs_max_capable_moment;
    return {
        std::clamp(m.x, -max.x, max.x),
        std::clamp(m.y, -max.y, max.y),
        std::clamp(m.z, -max.z, max.z),
    };
}

/**
 * sets the orientation of the rocket nozzle for gimbaling purposes
 * @param orientation the quaternion orientation relative to the body frame, with the unit q facing aft of the body (-z)
 */
void Rocket::set_engine_orientation(Quat orientation) {
    // normalize input
    double norm = std::sqrt(orientation.w*orientation.w + orientation.x*orientation.x +
                            orientation.y*orientation.y + orientation.z*orientation.z);
    orientation.w /= norm;
    orientation.x /= norm;
    orientation.y /= norm;
    orientation.z /= norm;

    if (orientation.w < 0) {
        orientation.w = -orientation.w;
        orientation.x = -orientation.x;
        orientation.y = -orientation.y;
        orientation.z = -orientation.z;
    }

    double angle = 2.0 * std::acos(std::max(-1.0, std::min(1.0, orientation.w)));
    double max_angle = active_stage().engine_gimball_range * M_PI / 180.0;

    if (angle <= max_angle) {
        q_engine = orientation;
        return;
    }

    // clamp to max gimbal angle
    double sin_half = std::sin(angle / 2.0);
    if (sin_half < 1e-9) {
        q_engine = {1, 0, 0, 0};
        return;
    }
    double half_max = max_angle / 2.0;
    double s = std::sin(half_max) / sin_half;
    q_engine = {std::cos(half_max), orientation.x * s, orientation.y * s, orientation.z * s};
}

/**
 * turns the active stage fins toward the commanded deflections
 * @param delta_cmd commanded deflection of each fin (rad)
 */
void Rocket::set_fin_deflection(const double* delta_cmd) {
    FinSet& f = active_stage().fins;
    double max_step = f.delta_dot_max * consts::TIME_STEP;

    for (int i = 0; i < f.N; i++) {
        double target = std::clamp(delta_cmd[i], -f.delta_max, f.delta_max);
        f.delta[i] += std::clamp(target - f.delta[i], -max_step, max_step);
    }
}
