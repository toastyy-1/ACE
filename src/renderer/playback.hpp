#pragma once

#include "sim_bridge.hpp"
#include <deque>
#include <vector>

// Turns the sim's snapshots, which arrive unevenly and out of step with the
// display, into smooth motion: the scene is shown a fraction of a frame behind
// the sim, interpolated between the snapshots on either side.

namespace renderer {

class Playback {
public:
    /**
     * @brief takes in the newest snapshots and advances the display clock
     * @param latest newest snapshots from the bridge (ECI)
     * @param now wall clock (s)
     * @param dt wall time since the last frame (s)
     * @return every rocket at the display time (ECI)
     */
    const std::vector<RocketSnapshot>& Update(std::vector<RocketSnapshot> latest, double now, double dt);

private:
    struct Entry { double t, wall; std::vector<RocketSnapshot> rockets; };
    std::deque<Entry> queue_;
    double clock_ = 0.0;   // sim time on screen (s)
    std::vector<RocketSnapshot> out_;
};

}
