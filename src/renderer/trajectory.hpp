#pragma once

#include "scene_context.hpp"
#include <string>
#include <unordered_map>

// Where each rocket goes if it coasts from here. A closed orbit that clears the
// ground is its osculating ellipse, drawn where it lies in inertial space right
// now. Anything else is integrated under the sim's J2 gravity (no thrust, drag,
// sun or moon) and, if it comes down, drawn over the turning Earth so it ends
// where the rocket would land.

namespace renderer {

class Predictor {
public:
    /**
     * @brief refreshes the paths that are due: the selected rocket's often, the rest a few times a second
     * @param rockets rockets this frame (ECEF)
     * @param primary index of the selected one
     * @param now wall clock (s)
     */
    void Update(const std::vector<RocketSnapshot>& rockets, int primary, double now);
    void Draw(const Scene& s);

private:
    struct Mark { Vec3 p; bool cross; std::string label; };
    struct Path {
        std::vector<Vec3>   pts;     // ECEF for an impact, ECI otherwise (m)
        std::vector<double> ts;      // sim time at each point, integrated paths only
        std::vector<Mark>   marks;   // same frame as pts
        bool   fixed = false;        // pts are ECEF
        double due = 0.0;            // wall clock of the next refresh
    };
    static void solve(const RocketSnapshot& s, Path& out);

    std::unordered_map<int, Path> paths_;
    std::vector<LineVertex> lines_;   // reused every frame
};

}
