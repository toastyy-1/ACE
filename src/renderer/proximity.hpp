#pragma once

#include "scene.hpp"
#include "sim_bridge.hpp"
#include <string>
#include <vector>

namespace renderer {

/**
 * @brief measures one rocket against the vehicle it wants to dock with, nose to nose
 * @param s the rocket (ECEF)
 * @param tgt its target vehicle (ECEF)
 * @return what the target panel shows, without the label
 */
HudTarget measureTarget(const RocketSnapshot& s, const RocketSnapshot& tgt);

// One line of the target panel.
struct TargetRow { const char* caption; std::string value; bool caution = false; };

/**
 * @brief the target panel's lines, which depend on how far away the target is
 */
std::vector<TargetRow> targetRows(const HudTarget& t);

}
