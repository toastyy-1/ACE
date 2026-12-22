// Copyright 2026 Tyler Wiggins
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include "types.hpp"
#include "planetary_constants.hpp"

class RoundEarth {
public:
    static RoundEarth& Get() {
        static RoundEarth earth;
        return earth;
    }

    // ground radius (m) under an ECEF position, or at a latitude/longitude
    double SurfaceRadius3D(const Vec3&) const { return planet::EARTH.radius; }
    double SurfaceRadius2D(double, double) const { return planet::EARTH.radius; }
};
