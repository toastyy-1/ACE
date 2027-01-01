// Copyright 2026 Tyler Wiggins
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <filesystem>
#include <string>
#include <vector>
#include "sim/inc/ins.hpp"
#include "sim/inc/rocket.hpp"

enum class Integrator { RK4, DOP853 };
enum class Gravity { J2, InverseSquare };

// sim.yaml
struct SimConfig {
    double time_step = 0.01;   // s
    double step_delay = 0.001; // s of real time
    double max_time = 0;       // s

    Integrator integrator = Integrator::RK4;
    bool drag = true;

    Gravity gravity = Gravity::J2;
    bool earth_rotation = true;
    planet::planetaryBody earth = planet::EARTH;
    planet::planetaryBody moon = planet::MOON;

    bool moon_gravity = true;
    bool sun_gravity = true;
    std::string ephemeris = "config/de440s.bsp";
    std::string epoch = "2026-01-01T00:00:00";
};

// single rocket in rocket.yaml
struct RocketConfig {
    std::string name;
    std::string fc;
    RocketProps props;

    double origin_lat = 0, origin_lon = 0; // deg
    double target_lat = 0, target_lon = 0; // deg
    std::string target_vehicle;            // name of another rocket (must match name)
    int collision_group = 0;

    bool start_in_orbit = false;
    bool start_in_eci = false;
    OrbitElements orbit;
    Vec3 eci_position{0, 0, 0}; // m
    Vec3 eci_velocity{0, 0, 0}; // m/s
    Quat attitude{1, 0, 0, 0};  // body to ECI
    Vec3 body_rates{0, 0, 0};   // rad/s, inertial, body frame

    bool track_data = false;                 // export flight data
    double export_interval = 0;              // sim seconds between rows in the csv
    std::vector<std::string> export_columns;
};

// the vehicles that exist in rocket.yaml
struct VehicleConfig {
    std::vector<RocketConfig> rockets;
};

// full config
struct Config {
    std::filesystem::path dir;
    SimConfig sim;
    ImuConfig imu;
    VehicleConfig vehicles;
};

Config load_config(const std::string& setup);
