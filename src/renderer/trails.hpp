#pragma once

#include "scene_context.hpp"
#include <unordered_map>

// The flown path of every rocket, recorded in ECEF whether or not it's shown.

namespace renderer {

class Trails {
public:
    void Update(const std::vector<RocketSnapshot>& states);   // ECEF
    void Draw(const Scene& s);

private:
    struct Point { Vec3 p; bool burn; };
    struct Trail { std::vector<Point> pts; RocketSnapshot last; };
    std::unordered_map<int, Trail> trails_;
    std::vector<LineVertex> lines_;   // reused every frame
};

}
