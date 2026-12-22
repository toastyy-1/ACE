#pragma once

#include "scene_context.hpp"
#include <unordered_map>

// Things that are only for show and that the sim knows nothing about: the smoke
// left behind in the air, and spent stages falling away after separation (gravity
// only, no drag).

namespace renderer {

class Effects {
public:
    void Update(const std::vector<RocketSnapshot>& rockets, const FlightLog& log);   // ECEF
    void Draw(const Scene& s);

private:
    struct Puff  { Vec3 p, axis; double born; float radius, alpha, phase; };   // ECEF
    struct Stage { StageShape shape; Vec3 r, v; Quat q; Vec3 spin; double born, t; };   // ECI
    void drop(const RocketSnapshot& before);

    std::unordered_map<int, RocketSnapshot> last_;
    std::unordered_map<int, double> nextPuff_;   // sim time
    std::vector<Puff>  puffs_;
    std::vector<Stage> stages_;
    std::vector<LineVertex> lines_;   // reused every frame
    unsigned count_ = 0;
};

}
