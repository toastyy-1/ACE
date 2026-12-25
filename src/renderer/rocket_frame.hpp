#pragma once

#include "scene.hpp"
#include "view.hpp"

namespace renderer {

/**
 * @brief drawn length of the engine bell, scaled from the active stage's radius
 * @param st the rocket
 * @return length from the gimbal pivot to the exit (m)
 */
double bellLength(const RocketSnapshot& st);

/**
 * @brief the active stage's fins, if a flight controller can move them
 * @param st the rocket
 * @return the fins, or null if there are none, they are fixed, or the rocket has exploded
 */
const FinSet* movingFins(const RocketSnapshot& st);

/**
 * @brief places a rocket in the scene for a backend to draw
 * @param st the rocket (ECEF)
 * @param view scene frame
 * @param thrust plume level [0,1]
 * @param det_time wall time since it exploded (s), negative = intact
 * @param now wall clock (s)
 */
RocketFrame makeRocketFrame(const RocketSnapshot& st, const ViewSpace& view, float thrust, double det_time, double now);

}
