// Copyright 2026 Tyler Wiggins
// SPDX-License-Identifier: Apache-2.0

#include "sim/inc/config.hpp"
#include "fkYAML/node.hpp"
#include <array>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <type_traits>

namespace fs = std::filesystem;
using fkyaml::node;

///////////////////////////////////////////////////////////////////////////////////////////////
// reading                                                                                   //
///////////////////////////////////////////////////////////////////////////////////////////////

/**
 * @brief reads a key into a value, which stays as it is if the key is missing or blank
 * structs are read by their from_node below, yaml lists fill a vector of anything that can be read
 * @param n mapping the key is in
 * @param key
 * @param value
 */
template <typename T>
static void read(const node& n, const char* key, T&& value) {
    if (!n.contains(key) || n.at(key).is_null()) return;
    try {
        n.at(key).get_value_inplace(value);
    } catch (const std::exception& e) {
        throw std::runtime_error(std::string(key) + ": " + e.what()); // every level adds its key, so the error ends up with the whole path
    }
}

// same, with a default that depends on other keys
template <typename T>
static void read(const node& n, const char* key, T& value, const std::type_identity_t<T>& fallback) {
    value = fallback;
    read(n, key, value);
}

// stops loading if something the sim can't do without is wrong
static void require(bool ok, const std::string& problem) {
    if (!ok) throw std::runtime_error(problem);
}

// a list of exactly N numbers
template <size_t N>
static std::array<double, N> numbers(const node& n) {
    require(n.is_sequence() && n.size() == N, "needs " + std::to_string(N) + " numbers");
    return n.get_value<std::array<double, N>>();
}

// one of a few names
template <typename T>
static T one_of(const node& n, std::initializer_list<std::pair<const char*, T>> names) {
    const std::string given = n.get_value<std::string>();
    std::string known;
    for (const auto& [name, value] : names) {
        if (given == name) return value;
        known += std::string(" ") + name;
    }
    throw std::runtime_error("'" + given + "' isn't one of:" + known);
}

///////////////////////////////////////////////////////////////////////////////////////////////
// values                                                                                    //
///////////////////////////////////////////////////////////////////////////////////////////////

// an angle the file has in degrees and the sim in radians
struct Degrees { double& rad; };

static void from_node(const node& n, Degrees& d) { d.rad = n.get_value<double>() * consts::DEG_TO_RAD; }

static void from_node(const node& n, Vec3& v) {
    const auto [x, y, z] = numbers<3>(n);
    v = {x, y, z};
}

static void from_node(const node& n, Quat& q) {
    const auto [w, x, y, z] = numbers<4>(n);
    q = Quat{w, x, y, z}.normalize();
}

// inertia tensor from its moments and products
static void from_node(const node& n, Mat3& I) {
    const auto [xx, yy, zz, xy, xz, yz] = numbers<6>(n);
    I = {{{ xx, -xy, -xz},
          {-xy,  yy, -yz},
          {-xz, -yz,  zz}}};
}

static void from_node(const node& n, Shape& s) {
    s = one_of<Shape>(n, {{"cylinder", Shape::Cylinder}, {"cone", Shape::Cone}, {"sphere", Shape::Sphere}});
}

static void from_node(const node& n, Integrator& i) {
    i = one_of<Integrator>(n, {{"rk4", Integrator::RK4}, {"dop853", Integrator::DOP853}});
}

static void from_node(const node& n, Gravity& g) {
    g = one_of<Gravity>(n, {{"j2", Gravity::J2}, {"inverse_square", Gravity::InverseSquare}});
}

///////////////////////////////////////////////////////////////////////////////////////////////
// sim.yaml                                                                                  //
///////////////////////////////////////////////////////////////////////////////////////////////

static void from_node(const node& n, SimConfig& c) {
    read(n, "time_step",      c.time_step);
    read(n, "step_delay",     c.step_delay);
    read(n, "max_time",       c.max_time);
    read(n, "integrator",     c.integrator);
    read(n, "drag",           c.drag);
    read(n, "gravity",        c.gravity);
    read(n, "earth_rotation", c.earth_rotation);
    read(n, "earth_gm",       c.earth.gm);
    read(n, "earth_j2",       c.earth.j2);
    read(n, "earth_radius",   c.earth.radius);
    read(n, "moon_gm",        c.moon.gm);
    read(n, "moon_gravity",   c.moon_gravity);
    read(n, "sun_gravity",    c.sun_gravity);
    read(n, "ephemeris",      c.ephemeris);
    read(n, "epoch",          c.epoch);
}

///////////////////////////////////////////////////////////////////////////////////////////////
// imu.yaml                                                                                  //
///////////////////////////////////////////////////////////////////////////////////////////////

static void from_node(const node& n, ImuSensorConfig& s) {
    read(n, "noise_std",    s.noise_std);
    read(n, "bias",         s.bias);
    read(n, "bias_walk",    s.bias_walk);
    read(n, "scale_factor", s.scale_factor);
    read(n, "range",        s.range);
}

static void from_node(const node& n, ImuConfig& c) {
    read(n, "seed",          c.seed);
    read(n, "accelerometer", c.acc);
    read(n, "gyroscope",     c.gyr);
}

///////////////////////////////////////////////////////////////////////////////////////////////
// rocket.yaml                                                                               //
///////////////////////////////////////////////////////////////////////////////////////////////

static void from_node(const node& n, Geometry& g) {
    read(n, "shape",  g.shape);
    read(n, "radius", g.radius);
    read(n, "cd",     g.cd);
}

static void from_node(const node& n, FinSet& f) {
    read(n, "count",                     f.N);
    read(n, "root_chord",                f.c_r);
    read(n, "tip_chord",                 f.c_t);
    read(n, "span",                      f.s);
    read(n, "sweep",                     f.x_t, f.c_r - f.c_t);
    read(n, "thickness",                 f.t);
    read(n, "distance",                  f.x_f, f.x_f - f.c_r); // x_f comes in as the stage's aft end
    read(n, "mass",                      f.m);
    read(n, "cant_deg",                  Degrees{f.delta_0});
    read(n, "max_deflection_deg",        Degrees{f.delta_max});
    read(n, "max_deflection_rate_deg_s", Degrees{f.delta_dot_max});

    require(f.N >= 3 && f.N <= FC_MAX_FINS && f.c_r > 0 && f.s > 0,
            "needs a count from 3 to " + std::to_string(FC_MAX_FINS) + ", a root_chord, and a span");
}

static void from_node(const node& n, Stage& s) {
    read(n, "id",                s.id);
    read(n, "geometry",          s.geometry);
    read(n, "dry_mass",          s.m_dry);
    read(n, "fuel_mass",         s.m_fuel);
    read(n, "length",            s.tip_to_end_length);
    read(n, "com_distance",      s.CoM_dist);
    read(n, "fuel_com_distance", s.fuel_CoM_dist, s.CoM_dist);
    read(n, "fuel_length",       s.fuel_length);
    read(n, "engine_distance",   s.engine_distance);
    read(n, "gimbal_range_deg",  s.engine_gimball_range);
    read(n, "rcs_max_moment",    s.rcs_max_capable_moment);
    read(n, "thrust_curve",      s.thrust_curve_file);

    s.m_fuel_full = s.m_fuel;
    if (s.geometry.shape == Shape::Sphere) s.tip_to_end_length = 2.0 * s.geometry.radius;
    if (s.geometry.shape == Shape::Cylinder) read(n, "fins", s.fins, {.x_f = s.tip_to_end_length}); // fins only work on a cylinder

    require(!s.thrust_curve_file.empty(), "needs a thrust_curve");
}

static void from_node(const node& n, RocketConfig& r) {
    read(n, "name",                     r.name);
    read(n, "fc",                       r.fc);

    read(n, "nosecone_length",          r.props.nosecone_length);
    read(n, "nosecone_mass",            r.props.nosecone_mass);
    read(n, "nosecone_com_distance",    r.props.nosecone_com_distance, (2.0 / 3.0) * r.props.nosecone_length);
    read(n, "inertia_kg_m2",            r.props.inertia);
    read(n, "stage",                    r.props.stages);

    read(n, "origin_lat",               r.origin_lat);
    read(n, "origin_lon",               r.origin_lon);
    read(n, "target_lat",               r.target_lat);
    read(n, "target_lon",               r.target_lon);
    read(n, "target_vehicle",           r.target_vehicle);
    read(n, "collision_group",          r.collision_group);

    read(n, "start_in_orbit",           r.start_in_orbit);
    read(n, "semi_major_axis_km",       r.orbit.semi_major_axis);
    read(n, "eccentricity",             r.orbit.eccentricity);
    read(n, "inclination_deg",          r.orbit.inclination);
    read(n, "raan_deg",                 r.orbit.raan);
    read(n, "arg_periapsis_deg",        r.orbit.arg_periapsis);
    read(n, "true_anomaly_deg",         r.orbit.true_anomaly);

    read(n, "start_in_eci",             r.start_in_eci);
    read(n, "eci_position_m",           r.eci_position);
    read(n, "eci_velocity_m_s",         r.eci_velocity);
    read(n, "initial_attitude_q",       r.attitude);
    read(n, "initial_body_rates_rad_s", r.body_rates);

    read(n, "track_data",               r.track_data);
    read(n, "export_interval",          r.export_interval);
    read(n, "export_columns",           r.export_columns);

    require(!r.props.stages.empty(), "needs at least one stage");
}

static void from_node(const node& n, VehicleConfig& c) {
    read(n, "rockets", c.rockets);
    require(!c.rockets.empty(), "needs at least one rocket");

    for (size_t i = 0; i < c.rockets.size(); i++) {
        if (c.rockets[i].name.empty()) c.rockets[i].name = "rocket_" + std::to_string(i);
    }
}

///////////////////////////////////////////////////////////////////////////////////////////////
// loading                                                                                   //
///////////////////////////////////////////////////////////////////////////////////////////////

// reads a yaml file into its struct, which stays as it is if there is no such file
template <typename T>
static void load(const fs::path& file, T& config) {
    if (!fs::exists(file)) return;
    try {
        std::ifstream in(file);
        node::deserialize(in).get_value_inplace(config);
    } catch (const std::exception& e) {
        throw std::runtime_error(file.string() + ": " + e.what());
    }
}

/**
 * @brief reads a thrust curve csv, every row is `time (s), thrust (N)`. the first line may be a header
 * @param file
 * @param propellant mass the curve burns (kg)
 * @return the curve
 */
static ThrustCurve load_thrust_curve(const fs::path& file, double propellant) {
    std::ifstream in(file);
    require(in.good(), file.string() + ": can't open this thrust curve");

    ThrustCurve curve(propellant);
    std::string line;
    bool first = true;
    for (int number = 1; std::getline(in, line); number++) {
        if (line.find_first_not_of(" \t\r") == std::string::npos) continue;

        std::istringstream row(line);
        double t = 0, thrust = 0;
        char comma = 0;
        const bool parsed = (row >> t >> comma >> thrust) && comma == ',' && (row >> std::ws).eof();
        const bool header = first && !parsed;
        first = false;
        if (header) continue;

        const bool later = curve.time().empty() || t > curve.time().back();
        require(parsed && later && t >= 0 && thrust >= 0,
                file.string() + " line " + std::to_string(number) + ": needs `time, thrust`, with time increasing and nothing negative");
        curve.add_point(t, thrust);
    }
    require(!curve.time().empty(), file.string() + ": has no thrust curve data");
    return curve;
}

Config load_config(const std::string& setup) try {
    Config config;
    config.dir = setup.find('/') == std::string::npos ? fs::path("config") / setup : fs::path(setup);
    if (!config.dir.has_filename()) config.dir = config.dir.parent_path(); // drop a trailing slash
    require(fs::exists(config.dir / "rocket.yaml"), "there is no " + (config.dir / "rocket.yaml").string());

    load(config.dir / "sim.yaml",    config.sim);
    load(config.dir / "imu.yaml",    config.imu);
    load(config.dir / "rocket.yaml", config.vehicles);

    for (RocketConfig& rocket : config.vehicles.rockets) {
        for (Stage& stage : rocket.props.stages) {
            stage.thrust_curve = load_thrust_curve(config.dir / stage.thrust_curve_file, stage.m_fuel);
        }
    }
    return config;
} catch (const std::exception& e) {
    std::cerr << "config error: " << e.what() << "\n";
    std::exit(1);
}
