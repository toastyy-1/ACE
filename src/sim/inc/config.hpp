// Copyright 2026 Tyler Wiggins
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <string>
#include <vector>
#include "sim/inc/rocket.hpp"

std::string find_setup(const std::string& setup);

struct RocketEntry {
    std::string name;
    bool track_data = false; // export this rocket's flight data to data/<name>.csv
    double export_interval = 0.0; // sim seconds between exported rows (0 = every step)
    std::vector<std::string> export_columns; // columns to export (empty = all)
    std::string fc; // folder in the setup's controllers/ or a path to a .so, empty for no controller
    double origin_lat = 0.0, origin_lon = 0.0;
    bool start_in_orbit = false; // start from orbit instead of origin_lat/origin_lon
    OrbitElements orbit;
    bool start_in_eci = false; // start from eci_position/eci_velocity instead
    Vec3 eci_position{0, 0, 0}, eci_velocity{0, 0, 0}; // m, m/s
    Quat attitude{1, 0, 0, 0}; // body to ECI
    Vec3 body_rates{0, 0, 0};  // inertial angular velocity inbody frame
    double target_lat = 0.0, target_lon = 0.0;
    std::string target_vehicle; 
    int collision_group = 0;
    RocketProps props;
};

struct SimConfig {
    double time_step = 0.01; // seconds
    double step_delay = 0.001; // seconds
    double max_time = 0.0; // seconds
    bool moon_gravity = true; 
    bool sun_gravity = true;
    bool drag = true;
    bool dop853 = false;
    std::string ephemeris = "config/de440s.bsp";
    std::string epoch = "2026-01-01T00:00:00";
    bool inverse_square_gravity = false;
    bool earth_rotation = true;
    double earth_gm = planet::EARTH.gm;
    double earth_j2 = planet::EARTH.j2;
    double earth_radius = planet::EARTH.radius;
    double moon_gm = planet::MOON.gm;
};

// reads the sims config file
SimConfig load_sim_config(const std::string& path);

// reads the rocket config file
std::vector<RocketEntry> load_rocket_config(const std::string& path);

// read the imu config file
ImuConfig load_imu_config(const std::string& path);

// reads a thrust curv
ThrustCurve load_thrust_curve(const std::string& path, const double total_initial_prop_mass_for_stage);
