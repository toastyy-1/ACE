#pragma once

#include "scene.hpp"
#include "scene_context.hpp"

namespace renderer {

/**
 * @brief gathers everything the HUD shows about the rockets
 * @param s this frame's scene
 * @return the frame, without the overlay toggles and camera name
 */
HudFrame buildHud(const Scene& s);

/**
 * @brief plain telemetry panel, labels and key legend for backends without their own HUD
 */
void drawBasicHud(RenderBackend& b, const HudFrame& hud);

}
