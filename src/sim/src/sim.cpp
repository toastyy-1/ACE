// Copyright 2026 Tyler Wiggins
// SPDX-License-Identifier: Apache-2.0

#include "sim/inc/sim.hpp"
#include "sim/inc/rocket.hpp"
#include "types.hpp"
#include <cmath>
#include <cstdio>
#include <iostream>
#include <thread>
#include <chrono>
#include "sim_constants.hpp"


namespace sim {

    /**
     * @brief blows up every pair of rockets that touched during the last step
     * @param rockets rocket array
     * @param t sim time
     */
    static void check_collisions(std::vector<Rocket>& rockets, double t) {
        for (size_t i = 0; i < rockets.size(); i++) {
            for (size_t j = i + 1; j < rockets.size(); j++) {
                Rocket& a = rockets[i];
                Rocket& b = rockets[j];
                if (a.is_exploded() || b.is_exploded() || !a.hits(b, consts::TIME_STEP)) continue;

                a.collide();
                b.collide();
                a.export_now();
                b.export_now();
                double speed = (a.get_state().v - b.get_state().v).mag();
                std::printf("COLLISION at t = %.2f s: %s hit %s at %.1f m/s\n",
                            t, a.get_name().c_str(), b.get_name().c_str(), speed);
                std::fflush(stdout);
            }
        }
    }

    /**
     * @brief initial constructor for the sim
     * @param setup config of the whole setup
     */
    Sim::Sim(const Config& setup) : config(setup) {
        SimConfig& c = config.sim;

        consts::TIME_STEP  = c.time_step;
        consts::STEP_DELAY = c.step_delay;
        consts::DOP853     = c.integrator == Integrator::DOP853;

        planet::EARTH = c.earth;
        planet::MOON  = c.moon;
        if (c.gravity == Gravity::InverseSquare) planet::EARTH.j2 = 0.0;
        if (!c.earth_rotation) planet::EARTH.rotation_rate = 0.0;

        if ((c.moon_gravity || c.sun_gravity) && !ephem.load(c.ephemeris, c.epoch)) {
            std::cerr << "config error: sun and moon gravity disabled\n";
            c.moon_gravity = c.sun_gravity = false;
        }
    }

    /**
     * @brief destructor for the sim
     */
    Sim::~Sim() {}

    /**
     * @brief runs the simulation. everything. literally the entire simulation is run in this one function! it drives the time step
     * @param hooks optional callbacks at the start, after every step, and at the end
     */
    void Sim::Run(const Hooks& hooks) {
        // array that holds all the rockets
        std::vector<Rocket> rocket_list = {};

        ///////////////////////////////////////////////////////////////////////////////////////////////
        // rocket placement process                                                                  //
        ///////////////////////////////////////////////////////////////////////////////////////////////
        for (const RocketConfig& rocket : config.vehicles.rockets) {
            rocket_list.emplace_back(rocket, config.sim, config.imu, &ephem);
            rocket_list.back().set_flight_controller(fc_sim_connector::load(rocket.fc, config.dir.string()));
        }

        fc_sim_connector::set_rockets(&rocket_list);

        // configure the rocket for starting settings
        if (hooks.on_start) hooks.on_start(t, rocket_list);

        // stop once max_time is reached
        while (running.load() && (config.sim.max_time <= 0 || t < config.sim.max_time - 1e-9)) {

            ///////////////////////////////////////////////////////////////////////////////////////////////
            // sim                                                                                       //
            ///////////////////////////////////////////////////////////////////////////////////////////////

            /*
                !!! NOTE !!! THE ROCKET SHOULD NOT BE CONTROLLED FROM HERE AT ALL ASSUMING THE FC IS ACTIVE
            */

            for (Rocket& r : rocket_list) r.update_mass();

            // update flight controllers
            for (Rocket& r : rocket_list) r.update_flight_controller(t);

            // for each rocket, perform sim calculations individually for each one through the list until every one is updated independently of one another
            for (size_t i = 0; i < rocket_list.size(); i++) {
                Rocket& r = rocket_list[i];
                r.apply_fc_commands();

                // update the position and orientation of the rocket
                r.update_dynamics_6DoF_RK4(t);

                // delete rocket if it exploded
                if (r.is_exploded()) {
                    r.life_countdown -= consts::TIME_STEP;
                    if (r.life_countdown <= 0) {
                        rocket_list.erase(rocket_list.begin() + i); // r dangles after this
                        i--;
                    }
                }
            }

            // increment time step
            t += consts::TIME_STEP;

            // collided rockets explode here, then get deleted above once life_countdown runs out
            check_collisions(rocket_list, t);

            if (hooks.on_step) hooks.on_step(t, rocket_list);

            // delay sim a bit so the renderer has something to show
            std::this_thread::sleep_for(std::chrono::duration<double>(consts::STEP_DELAY));
        }

        if (hooks.on_finish) hooks.on_finish(t, rocket_list);
    }

}
