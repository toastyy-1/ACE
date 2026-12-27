// Copyright 2026 Tyler Wiggins
// SPDX-License-Identifier: Apache-2.0

#include "renderer/sim_bridge.hpp"
#include "sim/inc/sim.hpp"

namespace renderer {

namespace {

/**
 * @brief copies what the renderer needs out of a rocket
 * @param rocket rocket to copy
 * @param t sim time (s)
 * @return the snapshot, without its id
 */
RocketSnapshot snapshot(const Rocket& rocket, double t) {
    const RocketState state = rocket.get_state();
    const RocketProps& props = rocket.get_props();
    const int active = rocket.active_stage_idx();
    const Stage& stage = props.stages[active];

    RocketSnapshot s;
    s.name         = rocket.get_name();
    s.t            = t;
    s.active_stage = active;
    s.throttle     = rocket.get_throttle();
    s.exploded     = state.detonation_active;
    s.collided     = state.collided;
    s.mass         = state.mass;
    s.fuel         = state.fuel;

    s.propellant   = state.fuel;
    for (size_t i = active; i < props.stages.size(); i++) {
        const Stage& st = props.stages[i];
        s.stack.push_back({st.geometry, st.tip_to_end_length, st.fins});
        s.length += st.tip_to_end_length;
        if ((int)i > active) s.propellant += st.m_fuel_full;
    }
    double s_engine = stage.tip_to_end_length - stage.engine_distance;
    s.cm_dist     = s.length - rocket.get_z_cm();
    s.engine_dist = s.length - s_engine;
    s.radius      = props.max_radius(active);
    s.nose_length = props.nosecone_length;
    s.has_engine  = stage.m_fuel_full > 0;

    s.r        = state.r;
    s.v        = state.v;
    s.a        = state.a;
    s.w        = state.w;
    s.a_grav   = state.a_grav;
    s.a_thrust = state.a_thrust;
    s.a_drag   = state.a_drag;
    s.q_rocket = state.q_rocket;
    s.q_engine = state.q_engine;
    s.start    = rocket.get_start_state();
    return s;
}

}

void SimBridge::Start() {
    if (!thread_.joinable()) thread_ = std::thread(&SimBridge::RunSim, this);
}

void SimBridge::SetReady() {
    {
        std::lock_guard<std::mutex> lk(ready_mutex_);
        ready_ = true;
    }
    ready_cv_.notify_all();
}

void SimBridge::Stop() {
    {
        std::lock_guard<std::mutex> lk(ready_mutex_);
        stopping_ = true;
    }
    ready_cv_.notify_all();
    sim_.Stop();
    if (thread_.joinable()) thread_.join();
}

std::vector<RocketSnapshot> SimBridge::Latest() const {
    std::lock_guard<std::mutex> lk(latest_mutex_);
    return latest_;
}

/**
 * @brief sim thread: waits for the renderer, then runs the sim to completion
 */
void SimBridge::RunSim() {
    {
        std::unique_lock<std::mutex> lk(ready_mutex_);
        ready_cv_.wait(lk, [this] { return ready_ || stopping_; });
        if (stopping_) return;
    }

    using wall_clock = std::chrono::steady_clock;
    sim_.Run({
        .on_start = [this](double t, const std::vector<Rocket>& rockets) {
            Publish(t, rockets);
            next_publish_ = wall_clock::now();
        },
        .on_step = [this](double t, const std::vector<Rocket>& rockets) {
            if (wall_clock::now() < next_publish_) return;
            Publish(t, rockets);
            next_publish_ = wall_clock::now() + std::chrono::milliseconds(10);
        },
        .on_finish = [this](double t, const std::vector<Rocket>& rockets) { Publish(t, rockets); },
    });
}

/**
 * @brief builds new snapshots and swaps them in for Latest()
 * @param t sim time (s)
 * @param rockets every rocket in the sim
 */
void SimBridge::Publish(double t, const std::vector<Rocket>& rockets) {
    scratch_.clear();
    scratch_.reserve(rockets.size());

    // rockets are only ever erased, in order, so the list is a subsequence of the last one
    size_t prev = 0;
    for (const Rocket& rocket : rockets) {
        RocketSnapshot s = snapshot(rocket, t);
        while (prev < latest_.size() && latest_[prev].name != s.name) prev++;
        s.id = prev < latest_.size() ? latest_[prev++].id : next_id_++;
        scratch_.push_back(std::move(s));
    }

    std::lock_guard<std::mutex> lk(latest_mutex_);
    latest_.swap(scratch_);
}

}
