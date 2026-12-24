// Copyright 2026 Tyler Wiggins
// SPDX-License-Identifier: Apache-2.0

#pragma once

// connects FC with rocket class

#include "flight-controller-api/fc_api.h"
#include <memory>
#include <string>
#include <vector>

class Rocket;

namespace fc_sim_connector {

/**
 * points fc_active_stage at a rocket for the duration of an fc_update call
 * @param r target rocket to answer queries from
 */
void begin(Rocket* r);

// kill
void end();

// every rocket in the sim
void set_rockets(const std::vector<Rocket>* rockets);

// a flight controller's entry point
struct Api {
    fc_state* (*init)(const fc_vehicle*) = nullptr;
    void (*update)(fc_state*, const fc_sensors*, fc_commands*) = nullptr;
    void (*free)(fc_state*) = nullptr;
};


Api load(const std::string& fc, const std::string& setup_dir);

struct StateDeleter {
    void (*free)(fc_state*) = nullptr;
    void operator()(fc_state* s) const { free(s); }
};

// owns whatever fc_init handed back
using State = std::unique_ptr<fc_state, StateDeleter>;

}
