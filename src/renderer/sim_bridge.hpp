// Copyright 2026 Tyler Wiggins
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include "sim/inc/rocket.hpp"
#include "types.hpp"
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace sim { class Sim; }

// the only link between the sim and the renderer
namespace renderer {

struct StageShape {
    Geometry geometry;
    double length = 0; // m
    FinSet fins;
};

// what the renderer knows about one rocket, lengths in m
struct RocketSnapshot {
    int id = 0;              // stable for the rocket's whole life
    std::string name;
    double t = 0;            // sim time (s)
    int active_stage = 0;
    double throttle = 0;
    bool exploded = false;
    bool collided = false;   // exploded by hitting another rocket
    double mass = 0, fuel = 0;
    double propellant = 0;   // in every stage still attached (kg), `fuel` is the active one
    double length = 0, cm_dist = 0, engine_dist = 0, radius = 0, nose_length = 0;
    bool has_engine = true;
    Vec3 r{}, v{}, a{}, w{}, a_grav{}, a_thrust{}, a_drag{};
    Quat q_rocket{1, 0, 0, 0}, q_engine{1, 0, 0, 0};
    std::vector<StageShape> stack;   // active stage first
    RocketStartState start{};
};

// runs the sim on its own thread and hands out snapshots of it
class SimBridge {
public:
    explicit SimBridge(sim::Sim& s) : sim_(s) {}
    ~SimBridge() { Stop(); }
    SimBridge(const SimBridge&) = delete;
    SimBridge& operator=(const SimBridge&) = delete;

    void Start();    // spawns the sim thread; the sim waits until SetReady()
    void SetReady(); // renderer has loaded, let the sim run
    void Stop();     // stops the sim and joins; safe to call twice, and before SetReady()
    std::vector<RocketSnapshot> Latest() const; // copy of the newest snapshots, thread safe

private:
    void RunSim();
    void Publish(double t, const std::vector<Rocket>& rockets);

    sim::Sim& sim_;
    std::thread thread_;

    std::mutex ready_mutex_;
    std::condition_variable ready_cv_;
    bool ready_ = false;
    bool stopping_ = false;

    mutable std::mutex latest_mutex_;
    std::vector<RocketSnapshot> latest_;  // written only by the sim thread
    std::vector<RocketSnapshot> scratch_; // sim thread only
    std::chrono::steady_clock::time_point next_publish_{};
    int next_id_ = 0;
};

}
