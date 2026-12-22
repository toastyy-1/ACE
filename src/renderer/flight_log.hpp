#pragma once

#include "sim_bridge.hpp"
#include <string>
#include <unordered_map>
#include <vector>

// What the renderer remembers about each rocket: its label, how hard its engine
// is burning, the moments worth calling out, and its flight profile. Read off the
// snapshots, and keyed by rocket id so it survives other rockets disappearing.

namespace renderer {

struct FlightEvent  { double t; std::string text; };
struct ProfilePoint { float range_km, alt_km; };

struct FlightRecord {
    std::string label;            // Greek letter of the launch latitude + ordinal
    bool   from_ground = false;
    bool   lifted = false;
    double pad_length = 0;        // full stack with the nose, as first seen (m)
    double pad_radius = 0;

    float  thrust = 0;            // [0,1] eased plume level
    double peak_force = 0;        // most thrust this stage has given (N)
    double fuel_full = 0;         // propellant when this stage took over (kg)
    int    stage = 0;
    double exploded_at = -1;      // wall clock (s), -1 = intact

    double mach = 0, q = 0;       // Mach number and dynamic pressure (Pa)
    double max_q = 0, max_q_t = 0;
    bool   past_mach1 = false, past_max_q = false, past_apogee = false, down = false, burning = false;

    std::vector<FlightEvent>  events;
    std::vector<ProfilePoint> profile;
};

class FlightLog {
public:
    /**
     * @brief brings every rocket's record up to date
     * @param states rockets this frame (ECEF)
     * @param now wall clock (s)
     * @param dt wall time since the last frame (s)
     */
    void Update(const std::vector<RocketSnapshot>& states, double now, double dt);

    const FlightRecord& Of(const RocketSnapshot& s) const;

private:
    FlightRecord& open(const RocketSnapshot& s);

    std::unordered_map<int, FlightRecord> records_;
    int band_count_[24] = {};     // rockets labelled so far per latitude band
};

}
