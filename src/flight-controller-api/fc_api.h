// Copyright 2026 Tyler Wiggins
// SPDX-License-Identifier: Apache-2.0

#ifndef FC_API_H
#define FC_API_H

/*
 * FLIGHT CONTROLLER API
 *
 * this is the only header a flight controller needs to include.
 * 
 * put your code in config/<setup>/controllers/<name>/ and set `fc: <name>` in config/<setup>/rocket.yaml,
 * `make SETUP=<setup>` builds every folder in there
 *
 * the sim calls fc_update once per time step. it hands you the sensors and you fill in the
 * fc_commands struct, which the sim applies after fc_update returns in a fixed order (see below)
 *
 */

#ifdef __cplusplus
#include "types.hpp"

typedef Vec3 fc_vec3;
typedef Quat fc_quat;

static_assert(sizeof(fc_vec3) == 3 * sizeof(double), "fc_vec3 must stay layout compatible with C");
static_assert(sizeof(fc_quat) == 4 * sizeof(double), "fc_quat must stay layout compatible with C");

extern "C" {
#else
#include <math.h>

typedef struct fc_vec3 { double x, y, z; } fc_vec3;
typedef struct fc_quat { double w, x, y, z; } fc_quat;
#endif

//////////////////////////////////////////////////////////////////////////////////////////////////////////////
// CONSTANTS
//////////////////////////////////////////////////////////////////////////////////////////////////////////////

#define FC_G0                  9.80665
#define FC_GM_EARTH            3.986004418e14
#define FC_EARTH_RADIUS        6378137.0
#define FC_EARTH_ROTATION_RATE 7.292115e-5
#define FC_J2                  1.08262668355e-3
#define FC_DEG_TO_RAD          0.017453292519943295769
#define FC_RAD_TO_DEG          57.295779513082320876
#define FC_MAX_FINS            8
#define FC_MAX_NAME            64

//////////////////////////////////////////////////////////////////////////////////////////////////////////////
// VEHICLE DESCRIPTION
//////////////////////////////////////////////////////////////////////////////////////////////////////////////

/**
 * fin i sits at an angle of 2*pi*i/N from body +x toward body +y
 */
typedef struct fc_fins {
    int N;                          /* number of fin */
    double c_r;                     /* root chord (m) */
    double c_t;                     /* tip chord (m) */
    double s;                       /* span (m) */
    double x_t;                     /* sweep length (m) */
    double x_f;                     /* root leading edge from the stage leading edge (m) */
    double delta_0;                 /* fixed cant angle (rad) */
    double delta_max;               /* max deflection (rad) */
    double delta_dot_max;           /* max deflection rate (rad/s) */
} fc_fins;

/**
 * stage spec set by the configuration file (sim.yaml). this is the starting state of the rocket and
 * will not be updated constantly
 */
typedef struct fc_stage {
    int id;
    double m_dry;                   /* dry mass (kg) */
    double m_fuel;                  /* propellant load at ignition (kg) */
    double isp;                     /* vacuum specific impulse (s) */
    double isp_sea_level;           /* sea level specific impulse (s), 0 if unmodelled */
    double tip_to_end_length;       /* stage length (m) */
    double CoM_dist;                /* CoM from the stage's leading edge, tanks full (m) */
    double fuel_CoM_dist;           /* full propellant column CoM from the leading edge (m) */
    double fuel_length;             /* full propellant column length (m) */
    double max_thrust;              /* rated motor thrust (N) */
    double engine_distance;         /* engine gimbal point from the leading edge (m) */
    double engine_gimbal_range_deg; /* max nozzle deflection off the body axis (degrees) */
    fc_vec3 rcs_max_moment;         /* per axis rcs torque authority (N-m), zero if no rcs */
    fc_fins fins;
} fc_stage;

/**
 * rocket spec data access struct
 */
typedef struct fc_vehicle {
    double radius;                  /* hull radius (m) */
    double nosecone_length;         /* nosecone length (m) */
    double nosecone_mass;           /* nosecone/payload mass (kg) */
    double nosecone_com_distance;   /* nosecone CoM back from the nose tip (m) */
    double Cd;                      /* drag coefficient */

    int num_stages;
    const fc_stage* stages;         /* num_stages entries */

    fc_vec3 r_origin_eci;           /* launch point at t = 0 (m, ECI) */
    fc_quat q_origin_eci;           /* launch attitude, body +z is nose */
    fc_vec3 r_target_ecef;          /* aim point, earth fixed. its norm is the terrain radius there */

    double time_step;               /* sim step, also the fc_update period (s) */

    char name[FC_MAX_NAME];           /* this rocket's name */
    char target_vehicle[FC_MAX_NAME]; /* target rocket */
} fc_vehicle;

//////////////////////////////////////////////////////////////////////////////////////////////////////////////
// SENSOR
//////////////////////////////////////////////////////////////////////////////////////////////////////////////

typedef struct fc_sensors {
    double t;        // mission time
    double dt;       // since the previous fc_update (s). zero on the first call

    // in body frame
    fc_vec3 a_spec;  // accelerometer
    fc_vec3 w;       // gyro

    // this exists to evaluate the gravity at a current position in the sim
    // you should ignore this and apply your own gravity model based on current position
    // if you want the fc to be real, but you can use this for debug if that's too hard at the moment
    fc_vec3 g;
} fc_sensors;

/**
 * index of the current active stage
 * use it to index fc_vehicle.stages, or something else entirely
 */
int fc_active_stage(void);

/**
 * @warning debug feature
 * a rocket's true state
 */
typedef struct fc_debug_rocket {
    double mass;        /* current total mass (kg) */
    double fuel;        /* propellant left across all remaining stages (kg) */
    fc_vec3 r, v, a;    /* ECI */
    fc_vec3 w;          /* inertial angular velocity, body frame */
    fc_quat q;          /* body to ECI */
    int active_stage;
    int exploded;
} fc_debug_rocket;

/**
 * @warning debug feature
 * true state of a rocket in rocket.yaml. rockets earlier in rocket.yaml have
 * already been stepped to the next time step when this is called so just be
 * aware of that because the states might not match up if you order it wrong!!!
 * @return 1 and fills out if that rocket exists, 0 if not
 */
int fc_debug_get_rocket(const char* name, fc_debug_rocket* out);

//////////////////////////////////////////////////////////////////////////////////////////////////////////////
// COMMANDS
//////////////////////////////////////////////////////////////////////////////////////////////////////////////

/**
 * what the fc wants the vehicle to do. after fc_update returns the sim
 * applies them in this order:
 *
 *   1 - cutoff
 *   2 - separate
 *   3 - light
 *   4 - launch_abort
 *   5 - gimbal
 *   6 - fin_delta
 *   7 - debug_rcs_on / debug_rcs_moment
 *   8 - debug_apply_force
 *
 * light, cutoff, separate and launch_abort are one shot active, and are cleared before every fc_update
 * everything else keeps whatever value you last wrote until you change it
 */
typedef struct fc_commands {
    int light;              /* light the active stage's solid motor */
    int separate;           /* separate stage and ready the new stage for instructions */
    int launch_abort;       /* blows the vehicle up on command (aura purposes) */

    /**
     * kill the active stage's motor (permanent). cutoff_fraction is how much of a full step's worth
     * of thrust to burn before the cutoff, clamped to [0, 1]. 0 cuts off immediately. use it if dt
     * is big enough that you want sub step accuracy for burn cutoff. this is just a sim convenience
     * so dont become too reliant on it, a real vehicle cant do this (for obvious reasons)
     */
    int cutoff;
    double cutoff_fraction;

    /**
     * nozzle orientation relative to the body frame. the identity quaternion points the nozzle straight
     * aft. any deflection past the stage's engine_gimbal_range_deg is clamped by the sim
     */
    fc_quat gimbal;

    /**
     * deflection of each fin on the active stage (rad). the same positive angle on
     * every fin rolls the rocket about body +z. the sim clamps these to delta_max and moves the fins at
     * delta_dot_max
     */
    double fin_delta[FC_MAX_FINS];

    /**
     * @warning debug feature
     * rcs on/off and the torque it should apply to the stage in body frame (RCS is an experimental
     * feature so it is not very fancy). moments past the stage's rcs_max_moment are clamped by the sim
     */
    int debug_rcs_on;
    fc_vec3 debug_rcs_moment;

    /**
     * @warning debug feature 
     * apply a force vector to the rocket outside of the propulsion, use for experimenting with orbits and such
     * this force is applied at the CoM as a vector in ECI
     */
    fc_vec3 debug_apply_force;
} fc_commands;

//////////////////////////////////////////////////////////////////////////////////////////////////////////////
// ENTRY POINTS
//////////////////////////////////////////////////////////////////////////////////////////////////////////////

/**
 * the flight controller's state. the sim never looks inside it, so define
 * struct fc_state however you like
 */
typedef struct fc_state fc_state;

/**
 * called once on the first step of this vehicle's life. vehicle stays valid until fc_free
 */
fc_state* fc_init(const fc_vehicle* vehicle);

/**
 * called once per sim time step, reads the sensors and writes what the vehicle should do into cmd
 */
void fc_update(fc_state* state, const fc_sensors* sensors, fc_commands* cmd);

/**
 * called when the vehicle is destroyed to free whatever fc stuff is allocated at the moment
 */
void fc_free(fc_state* state);

#ifdef __cplusplus
}
#endif

//////////////////////////////////////////////////////////////////////////////////////////////////////////////
// MATH HELPERS
//////////////////////////////////////////////////////////////////////////////////////////////////////////////

/**
 * C++ fc files already have these operators by including types.hpp. But if the FC is in C (likely) they exist so you dont
 * have to write all of the helper components by hand to interface with this api (you're welcome)
 */

static inline fc_vec3 fc_v3(double x, double y, double z) {
    fc_vec3 r; r.x = x; r.y = y; r.z = z; return r;
}
static inline fc_vec3 fc_v3_add(fc_vec3 a, fc_vec3 b) {
    return fc_v3(a.x + b.x, a.y + b.y, a.z + b.z);
}
static inline fc_vec3 fc_v3_sub(fc_vec3 a, fc_vec3 b) {
    return fc_v3(a.x - b.x, a.y - b.y, a.z - b.z);
}
static inline fc_vec3 fc_v3_scale(fc_vec3 a, double s) {
    return fc_v3(a.x * s, a.y * s, a.z * s);
}
static inline double fc_v3_dot(fc_vec3 a, fc_vec3 b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
static inline fc_vec3 fc_v3_cross(fc_vec3 a, fc_vec3 b) {
    return fc_v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}
static inline double fc_v3_norm(fc_vec3 a) {
    return sqrt(fc_v3_dot(a, a));
} // norm vec
static inline fc_vec3 fc_v3_unit(fc_vec3 a) {
    double n = fc_v3_norm(a);
    return n > 0.0 ? fc_v3_scale(a, 1.0 / n) : fc_v3(0.0, 0.0, 0.0);
} // build unit vector from regular vector

static inline fc_quat fc_q(double w, double x, double y, double z) {
    fc_quat q; q.w = w; q.x = x; q.y = y; q.z = z; return q;
}
static inline fc_quat fc_q_mul(fc_quat a, fc_quat b) {
    return fc_q(
        a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z,
        a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
        a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
        a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w);
} // quat multiplication
static inline fc_quat fc_q_conj(fc_quat a) { return fc_q(a.w, -a.x, -a.y, -a.z); } // quaternion conjugate
static inline fc_quat fc_q_normalize(fc_quat a) {
    double n = sqrt(a.w * a.w + a.x * a.x + a.y * a.y + a.z * a.z);
    return n > 0.0 ? fc_q(a.w / n, a.x / n, a.y / n, a.z / n) : fc_q(1.0, 0.0, 0.0, 0.0);
} // normalize quaternion

/**
 * rotate vector by quaternion
 */
static inline fc_vec3 fc_q_rotate(fc_quat q, fc_vec3 u) {
    fc_vec3 qv = fc_v3(q.x, q.y, q.z);
    fc_vec3 t = fc_v3_cross(qv, u);
    return fc_v3_add(fc_v3_add(u, fc_v3_scale(t, 2.0 * q.w)), fc_v3_scale(fc_v3_cross(qv, t), 2.0));
}

/**
 * transforms from ECEF to ECI
 */
static inline fc_vec3 fc_ecef_to_eci(fc_vec3 p, double t) {
    double th = FC_EARTH_ROTATION_RATE * t;
    double c = cos(th), s = sin(th);
    return fc_v3(c * p.x - s * p.y, s * p.x + c * p.y, p.z);
}
static inline fc_vec3 fc_eci_to_ecef(fc_vec3 p, double t) { return fc_ecef_to_eci(p, -t); }

/**
 * inertaial v of a point fixed to the spinning earth
 */
static inline fc_vec3 fc_surface_velocity_eci(fc_vec3 r_eci) {
    return fc_v3(-FC_EARTH_ROTATION_RATE * r_eci.y, FC_EARTH_ROTATION_RATE * r_eci.x, 0.0);
}

/**
 * j2 gravity in ECI coords
 */
static inline fc_vec3 fc_gravity_j2(fc_vec3 r) {
    double rn = fc_v3_norm(r);
    if (rn < 1.0) return fc_v3(0.0, 0.0, 0.0);

    double rn_sq = rn * rn;
    double term = FC_GM_EARTH / (rn_sq * rn);
    double zr2 = (r.z * r.z) / rn_sq;
    double k = 1.5 * FC_J2 * (FC_EARTH_RADIUS * FC_EARTH_RADIUS) / rn_sq;

    return fc_v3(
        -term * r.x * (1.0 + k * (1.0 - 5.0 * zr2)),
        -term * r.y * (1.0 + k * (1.0 - 5.0 * zr2)),
        -term * r.z * (1.0 + k * (3.0 - 5.0 * zr2)));
}

// stage helpers
static inline double fc_stage_exhaust_velocity(const fc_stage* s) { return s->isp * FC_G0; }
static inline double fc_stage_max_mass_flow(const fc_stage* s) {
    return s->isp > 0.0 ? s->max_thrust / fc_stage_exhaust_velocity(s) : 0.0;
}
// burn time at full thrust with a full tank
static inline double fc_stage_burn_time(const fc_stage* s) {
    double mdot = fc_stage_max_mass_flow(s);
    return mdot > 0.0 ? s->m_fuel / mdot : 0.0;
}

// a stage's ideal delta v if considering the payload
static inline double fc_stage_delta_v_with_payload(const fc_stage* s, double payload_mass) {
    double m_empty = s->m_dry + payload_mass;
    return m_empty > 0.0 ? fc_stage_exhaust_velocity(s) * log((m_empty + s->m_fuel) / m_empty) : 0.0;
}

// a stage's ideal delta v with nothing on top of it
static inline double fc_stage_delta_v(const fc_stage* s) {
    return fc_stage_delta_v_with_payload(s, 0.0);
}

#endif
// hey if you're reading this :)