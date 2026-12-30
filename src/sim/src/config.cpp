// Copyright 2026 Tyler Wiggins
// SPDX-License-Identifier: Apache-2.0

#include "sim/inc/config.hpp"
#include "fkYAML/node.hpp"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

/**
 * @brief finds the folder a setup's yaml files are in, exits if there isn't one
 * @param setup folder name in config/, or a path to a folder
 * @return the setup's folder, without a trailing slash
 */
std::string find_setup(const std::string& setup) {
    namespace fs = std::filesystem;
    fs::path dir = setup.find('/') == std::string::npos ? fs::path("config") / setup : fs::path(setup);
    dir = dir.lexically_normal();
    if (!dir.has_filename()) dir = dir.parent_path();
    if (fs::exists(dir / "rocket.yaml")) return dir.string();

    std::cerr << "config error: no rocket.yaml in '" << dir.string() << "'. setups in config/:";
    std::error_code ec;
    for (const auto& e : fs::directory_iterator("config", ec)) {
        if (fs::exists(e.path() / "rocket.yaml", ec)) std::cerr << " " << e.path().filename().string();
    }
    std::cerr << "\n";
    std::exit(1);
}

// @todo add doc
/**
 * @brief
 * @tparam T
 * @param n
 * @param key
 * @param fallback
 * @return
 */
template <typename T>
static T value_or(const fkyaml::node& n, const char* key, T fallback) {
    if (n.is_mapping() && n.contains(key)) {
        try {
            return n.at(key).get_value<T>();
        } catch (...) {
        }
    }
    return fallback;
}

/**
 * @brief reads a 3 element number list
 * @param n mapping holding the list
 * @param key list's key
 * @param out set to the list if it's valid
 * @return true if the key held 3 numbers
 */
static bool read_vec3(const fkyaml::node& n, const char* key, Vec3& out) {
    if (!n.is_mapping() || !n.contains(key)) return false;
    const fkyaml::node& l = n.at(key);
    if (!l.is_sequence() || l.size() != 3) return false;
    try {
        out = {l[0].get_value<double>(), l[1].get_value<double>(), l[2].get_value<double>()};
    } catch (...) {
        return false;
    }
    return true;
}

/**
 * @brief parses a yaml file, printing the error if it can't
 * @param path yaml file to read
 * @return the root node, null if the file couldn't be parsed
 */
static fkyaml::node parse_yaml(const std::string& path) {
    try {
        std::ifstream file(path);
        return fkyaml::node::deserialize(file);
    } catch (const fkyaml::exception& err) {
        std::cerr << "config error: could not parse '" << path << "': " << err.what() << "\n";
    }
    return fkyaml::node();
}

/**
 * @brief reads the sim settings (time step and such), rockets live in their own file
 * @param path sim yaml file
 * @return sim settings, missing keys keep their defaults
 */
SimConfig load_sim_config(const std::string& path) {
    fkyaml::node root = parse_yaml(path);

    SimConfig cfg;

    cfg.time_step = value_or(root, "time_step", cfg.time_step);
    cfg.step_delay = value_or(root, "step_delay", cfg.step_delay);
    cfg.max_time = value_or(root, "max_time", cfg.max_time);
    cfg.moon_gravity = value_or(root, "moon_gravity", cfg.moon_gravity);
    cfg.sun_gravity = value_or(root, "sun_gravity", cfg.sun_gravity);
    cfg.drag = value_or(root, "drag", cfg.drag);
    cfg.ephemeris = value_or(root, "ephemeris", cfg.ephemeris);
    cfg.epoch = value_or(root, "epoch", cfg.epoch);

    std::string integrator = value_or(root, "integrator", std::string("rk4"));
    cfg.dop853 = integrator == "dop853";
    if (integrator != "rk4" && integrator != "dop853") {
        std::cerr << "config error: '" << path << "' integrator must be rk4 or dop853, using rk4\n";
    }

    std::string gravity = value_or(root, "gravity", std::string("j2"));
    cfg.inverse_square_gravity = gravity == "inverse_square";
    if (gravity != "j2" && gravity != "inverse_square") {
        std::cerr << "config error: '" << path << "' gravity must be j2 or inverse_square, using j2\n";
    }
    cfg.earth_rotation = value_or(root, "earth_rotation", cfg.earth_rotation);
    cfg.earth_gm = value_or(root, "earth_gm", cfg.earth_gm);
    cfg.earth_j2 = value_or(root, "earth_j2", cfg.earth_j2);
    cfg.earth_radius = value_or(root, "earth_radius", cfg.earth_radius);
    cfg.moon_gm = value_or(root, "moon_gm", cfg.moon_gm);
    if (cfg.earth_gm <= 0 || cfg.earth_radius <= 0 || cfg.moon_gm <= 0) {
        std::cerr << "config error: '" << path << "' earth_gm, earth_radius, and moon_gm must be > 0, using defaults\n";
        cfg.earth_gm = planet::EARTH.gm;
        cfg.earth_radius = planet::EARTH.radius;
        cfg.moon_gm = planet::MOON.gm;
    }

    return cfg;
}

// reads a stage's fins, s needs its geometry and length set first
static FinSet read_fins(const fkyaml::node& st, const Stage& s, const std::string& where) {
    if (!st.is_mapping() || !st.contains("fins")) return {};
    const fkyaml::node& n = st.at("fins");

    FinSet f;
    f.N             = value_or(n, "count", 0);
    f.c_r           = value_or(n, "root_chord", 0.0);
    f.c_t           = value_or(n, "tip_chord", 0.0);
    f.s             = value_or(n, "span", 0.0);
    f.x_t           = value_or(n, "sweep", f.c_r - f.c_t);
    f.t             = value_or(n, "thickness", 0.0);
    f.x_f           = value_or(n, "distance", s.tip_to_end_length - f.c_r);
    f.m             = value_or(n, "mass", 0.0);
    f.delta_0       = value_or(n, "cant_deg", 0.0) * consts::DEG_TO_RAD;
    f.delta_max     = value_or(n, "max_deflection_deg", 0.0) * consts::DEG_TO_RAD;
    f.delta_dot_max = value_or(n, "max_deflection_rate_deg_s", INFINITY) * consts::DEG_TO_RAD;

    if (s.geometry.shape != Shape::Cylinder) {
        std::cerr << "config error: " << where << " fins only work on a cylinder stage, ignoring\n";
        return {};
    }
    if (f.N < 3 || f.N > FC_MAX_FINS || f.c_r <= 0 || f.s <= 0 || f.c_t < 0 || f.t < 0 || f.m < 0 || f.delta_max < 0 || f.delta_dot_max < 0) {
        std::cerr << "config error: " << where << " fins need count from 3 to " << FC_MAX_FINS << ", root_chord and span > 0, "
                  << "and tip_chord, thickness, mass, and the deflection limits can't be negative, ignoring\n";
        return {};
    }
    return f;
}

/**
 * @brief reads the list of columns to export
 * @param n rocket entry
 * @param where rocket the errors are about
 * @return the names, empty (every column) if there is no valid list
 */
static std::vector<std::string> read_export_columns(const fkyaml::node& n, const std::string& where) {
    if (!n.is_mapping() || !n.contains("export_columns")) return {};
    try {
        return n.at("export_columns").get_value<std::vector<std::string>>();
    } catch (...) {
        std::cerr << "config error: " << where << " export_columns must be a list of column names, exporting all of them\n";
        return {};
    }
}

/**
 * @brief reads every rocket entry and its stages
 * @param path rocket yaml file, stage thrust_curve paths are relative to its folder
 * @return one entry per rocket
 */
std::vector<RocketEntry> load_rocket_config(const std::string& path) {
    fkyaml::node root = parse_yaml(path);

    std::vector<RocketEntry> rockets;

    std::filesystem::path config_dir = std::filesystem::path(path).parent_path();

    if (root.is_mapping() && root.contains("rockets") && root["rockets"].is_sequence()) {
        size_t ri = 0;
        for (const fkyaml::node& rn : root["rockets"]) {
            RocketEntry rocket;

            rocket.name       = value_or(rn, "name", "rocket_" + std::to_string(ri));
            rocket.track_data = value_or(rn, "track_data", false);
            rocket.export_interval = value_or(rn, "export_interval", rocket.export_interval);
            rocket.export_columns = read_export_columns(rn, "'" + path + "' rocket " + std::to_string(ri));
            rocket.fc = value_or(rn, "fc", std::string());

            rocket.origin_lat = value_or(rn, "origin_lat", 0.0);
            rocket.origin_lon = value_or(rn, "origin_lon", 0.0);
            rocket.target_lat = value_or(rn, "target_lat", 0.0);
            rocket.target_lon = value_or(rn, "target_lon", 0.0);
            rocket.target_vehicle = value_or(rn, "target_vehicle", std::string());
            rocket.collision_group = value_or(rn, "collision_group", 0);

            rocket.start_in_orbit = value_or(rn, "start_in_orbit", false);
            rocket.orbit.semi_major_axis = value_or(rn, "semi_major_axis_km", 0.0);
            rocket.orbit.eccentricity    = value_or(rn, "eccentricity", 0.0);
            rocket.orbit.inclination     = value_or(rn, "inclination_deg", 0.0);
            rocket.orbit.raan            = value_or(rn, "raan_deg", 0.0);
            rocket.orbit.arg_periapsis   = value_or(rn, "arg_periapsis_deg", 0.0);
            rocket.orbit.true_anomaly    = value_or(rn, "true_anomaly_deg", 0.0);
            if (rocket.start_in_orbit && (rocket.orbit.semi_major_axis <= 0 || rocket.orbit.eccentricity < 0 || rocket.orbit.eccentricity >= 1)) {
                std::cerr << "config error: '" << path << "' rocket " << ri
                          << " starting in orbit needs semi_major_axis_km > 0 and 0 <= eccentricity < 1\n";
            }

            rocket.start_in_eci = value_or(rn, "start_in_eci", false);
            if (rocket.start_in_eci) {
                bool ok = read_vec3(rn, "eci_position_m", rocket.eci_position) && read_vec3(rn, "eci_velocity_m_s", rocket.eci_velocity);
                if (!ok || rocket.eci_position.mag() <= 0) {
                    std::cerr << "config error: '" << path << "' rocket " << ri
                              << " starting in eci needs 3 element eci_position_m (nonzero) and eci_velocity_m_s\n";
                }
                if (rocket.start_in_orbit) {
                    std::cerr << "config error: '" << path << "' rocket " << ri << " can't set both start_in_orbit and start_in_eci\n";
                }
            }

            bool has_q = rn.is_mapping() && rn.contains("initial_attitude_q");
            bool has_w = rn.is_mapping() && rn.contains("initial_body_rates_rad_s");
            if ((has_q || has_w) && !rocket.start_in_orbit && !rocket.start_in_eci) {
                std::cerr << "config error: '" << path << "' rocket " << ri
                          << " initial_attitude_q and initial_body_rates_rad_s only apply with start_in_orbit or start_in_eci, ignoring\n";
            } else {
                if (has_q) {
                    const fkyaml::node& qn = rn["initial_attitude_q"];
                    double c[4] = {};
                    bool ok = qn.is_sequence() && qn.size() == 4;
                    for (int k = 0; ok && k < 4; k++) {
                        try { c[k] = qn[k].get_value<double>(); } catch (...) { ok = false; }
                    }
                    Quat q = {c[0], c[1], c[2], c[3]};
                    if (ok && q.norm() > 1e-12) {
                        rocket.attitude = q.normalize();
                    } else {
                        std::cerr << "config error: '" << path << "' rocket " << ri
                                  << " initial_attitude_q must be 4 numbers [w, x, y, z] (nonzero), using identity\n";
                    }
                }
                if (has_w && !read_vec3(rn, "initial_body_rates_rad_s", rocket.body_rates)) {
                    std::cerr << "config error: '" << path << "' rocket " << ri
                              << " initial_body_rates_rad_s must be 3 numbers, using zero\n";
                }
            }

            rocket.props.nosecone_length = value_or(rn, "nosecone_length", rocket.props.nosecone_length);
            rocket.props.nosecone_mass = value_or(rn, "nosecone_mass", rocket.props.nosecone_mass);
            rocket.props.nosecone_com_distance = value_or(rn, "nosecone_com_distance", (2.0 / 3.0) * rocket.props.nosecone_length);

            if (rn.is_mapping() && rn.contains("inertia_kg_m2")) {
                const fkyaml::node& in = rn["inertia_kg_m2"];
                double I[6] = {};
                bool ok = in.is_sequence() && in.size() == 6;
                for (int k = 0; ok && k < 6; k++) {
                    try { I[k] = in[k].get_value<double>(); } catch (...) { ok = false; }
                }
                ok = ok && I[0] > 0 && I[1] > 0 && I[2] > 0;
                if (ok) {
                    Mat3& T = rocket.props.inertia;
                    T.m[0][0] = I[0]; T.m[1][1] = I[1]; T.m[2][2] = I[2];
                    T.m[0][1] = T.m[1][0] = -I[3];
                    T.m[0][2] = T.m[2][0] = -I[4];
                    T.m[1][2] = T.m[2][1] = -I[5];
                    rocket.props.fixed_inertia = true;
                } else {
                    std::cerr << "config error: '" << path << "' rocket " << ri
                              << " inertia_kg_m2 must be 6 numbers [Ixx, Iyy, Izz, Ixy, Ixz, Iyz] with positive moments, ignoring\n";
                }
            }

            bool has_stages = rn.is_mapping() && rn.contains("stage") && rn["stage"].is_sequence();
            if (!has_stages || rn["stage"].empty()) {
                std::cerr << "config error: '" << path << "' rocket " << ri
                          << " must define at least one stage entry\n";
            }

            if (has_stages) {
                size_t si = 0;
                for (const fkyaml::node& st : rn["stage"]) {
                    Stage s;

                    s.id                    = value_or(st, "id", 0.0);
                    s.m_dry                 = value_or(st, "dry_mass", 0.0);
                    s.m_fuel                = value_or(st, "fuel_mass", 0.0);
                    s.m_fuel_full           = s.m_fuel;
                    s.tip_to_end_length     = value_or(st, "length", 0.0);
                    s.CoM_dist              = value_or(st, "com_distance", 0.0);
                    s.fuel_CoM_dist         = value_or(st, "fuel_com_distance", s.CoM_dist);
                    s.fuel_length           = value_or(st, "fuel_length", 0.0);
                    s.engine_distance       = value_or(st, "engine_distance", 0.0);
                    s.engine_gimball_range  = value_or(st, "gimbal_range_deg", 0.0);

                    fkyaml::node geo = st.is_mapping() && st.contains("geometry") ? st["geometry"] : fkyaml::node();
                    std::string shape = value_or(geo, "shape", std::string("cylinder"));
                    s.geometry.radius = value_or(geo, "radius", 0.0);
                    s.geometry.cd     = value_or(geo, "cd", s.geometry.cd);
                    if (shape == "cone") {
                        s.geometry.shape = Shape::Cone;
                    } else if (shape == "sphere") {
                        s.geometry.shape = Shape::Sphere;
                        s.tip_to_end_length = 2.0 * s.geometry.radius;
                    } else if (shape != "cylinder") {
                        std::cerr << "config error: rocket " << ri << " stage " << si
                                  << " geometry shape must be cylinder, cone, or sphere\n";
                    }
                    if (s.geometry.radius <= 0) {
                        std::cerr << "config error: rocket " << ri << " stage " << si
                                  << " geometry radius must be > 0\n";
                    }

                    s.fins = read_fins(st, s, "rocket " + std::to_string(ri) + " stage " + std::to_string(si));

                    std::string curve_file = value_or(st, "thrust_curve", std::string());
                    if (curve_file.empty()) {
                        std::cerr << "config error: '" << path << "' rocket " << ri << " stage " << si
                                  << " must set a thrust_curve csv\n";
                    } else {
                        s.thrust_curve_file = (config_dir / curve_file).string();
                        s.thrust_curve = load_thrust_curve(s.thrust_curve_file, s.m_fuel);
                    }

                    if (st.is_mapping() && st.contains("rcs_max_moment")) {
                        const fkyaml::node& rcs = st["rcs_max_moment"];
                        if (rcs.is_sequence() && rcs.size() == 3) {
                            s.rcs_max_capable_moment = {
                                rcs[0].get_value<double>(),
                                rcs[1].get_value<double>(),
                                rcs[2].get_value<double>(),
                            };
                        } else {
                            std::cerr << "config error: rocket " << ri << " stage " << si
                                      << " rcs_max_moment must be a 3-element array, ignoring\n";
                        }
                    }

                    rocket.props.stages.push_back(s);
                    si++;
                }
            }

            rockets.push_back(rocket);
            ri++;
        }
    }

    for (RocketEntry& rocket : rockets) {
        const std::string& target = rocket.target_vehicle;
        if (target.empty()) continue;
        bool found = target != rocket.name && target.size() < FC_MAX_NAME &&
                     std::any_of(rockets.begin(), rockets.end(), [&](const RocketEntry& other) { return other.name == target; });
        if (!found) {
            std::cerr << "config error: '" << path << "' " << rocket.name << " target_vehicle '" << target
                      << "' must be the name of another rocket (under " << FC_MAX_NAME << " characters), ignoring\n";
            rocket.target_vehicle.clear();
        }
    }

    if (rockets.empty()) {
        std::cerr << "config error: '" << path << "' must define at least one rocket entry\n";
    }

    return rockets;
}

/**
 * @brief reads one sensor's error model
 * @param root imu yaml root
 * @param key sensor's key (accelerometer or gyroscope)
 * @param s sensor defaults, missing keys keep them
 * @param path imu yaml file, for error messages
 * @return the sensor's error model
 */
static ImuSensorConfig read_imu_sensor(const fkyaml::node& root, const char* key, ImuSensorConfig s, const std::string& path) {
    if (!root.is_mapping() || !root.contains(key)) return s;
    const fkyaml::node& n = root[key];

    ImuSensorConfig fallback = s;
    s.noise_std = value_or(n, "noise_std", s.noise_std);
    s.bias_walk = value_or(n, "bias_walk", s.bias_walk);
    s.scale_factor = value_or(n, "scale_factor", s.scale_factor);
    s.range = value_or(n, "range", s.range);
    if (n.is_mapping() && n.contains("bias") && !read_vec3(n, "bias", s.bias)) {
        std::cerr << "config error: '" << path << "' " << key << " bias must be 3 numbers, using default\n";
    }
    if (s.noise_std < 0 || s.bias_walk < 0 || s.range < 0) {
        std::cerr << "config error: '" << path << "' " << key << " noise_std, bias_walk, and range can't be negative, using defaults\n";
        s.noise_std = fallback.noise_std;
        s.bias_walk = fallback.bias_walk;
        s.range = fallback.range;
    }
    return s;
}

/**
 * @brief reads the imu error model, used by every rocket's INS
 * @param path imu yaml file, if it doesn't exist the defaults are used
 * @return imu settings, missing keys keep their defaults
 */
ImuConfig load_imu_config(const std::string& path) {
    ImuConfig cfg;
    if (!std::filesystem::exists(path)) return cfg;

    fkyaml::node root = parse_yaml(path);

    cfg.seed = value_or(root, "seed", cfg.seed);
    cfg.acc = read_imu_sensor(root, "accelerometer", cfg.acc, path);
    cfg.gyr = read_imu_sensor(root, "gyroscope", cfg.gyr, path);

    return cfg;
}

/**
 * @brief reads a thrust curve csv. every row is `time (s), thrust (N)`, the first line may be a
 * header and blank lines are skipped
 * @param path csv file to read
 * @return the curve's time and thrust samples, empty if the file is missing or malformed
 */
ThrustCurve load_thrust_curve(const std::string& path, const double total_initial_prop_mass_for_stage) {
    std::ifstream file(path);
    if (!file) {
        std::cerr << "config error: could not open thrust curve '" << path << "'\n";
        return {};
    }

    ThrustCurve tc(total_initial_prop_mass_for_stage);
    std::string line;
    int line_num = 0;
    bool header_allowed = true;

    while (std::getline(file, line)) {
        line_num++;
        if (line.find_first_not_of(" \t\r") == std::string::npos) continue;

        std::istringstream row(line);
        double t = 0, thrust = 0;
        char comma = 0;
        bool parsed = (row >> t >> comma >> thrust) && comma == ',' && (row >> std::ws).eof();

        bool is_header = !parsed && header_allowed;
        header_allowed = false;
        if (is_header) continue;

        if (!parsed) {
            std::cerr << "config error: '" << path << "' line " << line_num << " must be `time, thrust`\n";
            return {};
        }
        if (t < 0 || thrust < 0) {
            std::cerr << "config error: '" << path << "' line " << line_num << " time and thrust can't be negative\n";
            return {};
        }
        if (!tc.time().empty() && t <= tc.time().back()) {
            std::cerr << "config error: '" << path << "' line " << line_num << " time must be increasing\n";
            return {};
        }

        tc.add_point(t, thrust);
    }

    if (tc.time().empty()) {
        std::cerr << "config error: '" << path << "' has no thrust curve data\n";
    }

    return tc;
}
