// Copyright 2026 Tyler Wiggins
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <atomic>
#include <functional>
#include <vector>
#include "types.hpp"
#include "sim/inc/config.hpp"
#include "sim/inc/rocket.hpp"

namespace sim {

    // optional callbacks from Sim::Run, called on the sim thread with the sim time (s)
    struct Hooks {
        std::function<void(double t, const std::vector<Rocket>&)> on_start;  // rockets placed
        std::function<void(double t, const std::vector<Rocket>&)> on_step;   // after every step
        std::function<void(double t, const std::vector<Rocket>&)> on_finish; // loop ended
    };

    class Sim {
    public:

        explicit Sim(const Config& setup);
        ~Sim();
        void Run(const Hooks& hooks = {});
        void Stop() { running.store(false); }
        bool is_running() const { return running.load(); }

    private:
        Config config;
        double t = 0;
        Ephemeris ephem; // sun and moon positions
        std::atomic<bool> running{true};
    };

}
