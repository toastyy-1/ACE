#pragma once

#include "render_types.hpp"
#include "view.hpp"

// The camera. It always looks at the selected rocket (or at a point flown away
// from it) with the local horizon level, in one of three ways:
//   ORBIT  circles the rocket, referenced to north
//   CHASE  the same, but turns with the rocket's ground track
//   PAD    stands at the launch site and tracks the rocket through a long lens

namespace renderer {

enum class ViewMode { Orbit, Chase, Pad };

// What the camera needs to know about the selected rocket (ECEF, m).
struct CameraTarget {
    Vec3   r{}, air_v{};     // position and velocity relative to the ground
    Vec3   pad{}, aim{};     // launch site and aim point
    bool   has_pad = false;
    double size = 20.0;      // longest dimension
    double blast = 0;        // radius of its explosion, 0 when there is none
};

class CameraRig {
public:
    void Input(const FrameInput& in, double dt, const CameraTarget& tgt);

    /**
     * @brief starts following another rocket, gliding over if it's close by
     * @param from ECEF position of the rocket followed until now (m)
     * @param to ECEF position of the new one (m)
     */
    void Retarget(const Vec3& from, const Vec3& to);

    /**
     * @brief advances the camera by one frame
     * @param tgt the selected rocket
     * @param view scene frame, centred on that rocket
     * @param dt wall time since the last frame (s)
     */
    RCamera Update(const CameraTarget& tgt, const ViewSpace& view, double dt);

    const char* Name() const;

private:
    double minDist(const CameraTarget& t) const;
    void   heading(const CameraTarget& tgt, const Vec3& up, double dt);

    ViewMode mode_ = ViewMode::Orbit;
    bool   framed_ = false;

    // Where the controls point, and the eased values actually shown.
    double yaw_ = 0.0, pitch_ = 0.12, dist_ = 0.05;   // rad, rad, km
    double yawNow_ = 0.0, pitchNow_ = 0.12, distNow_ = 0.05;
    double zoom_ = 1.0;           // PAD lens, 1 = the rocket fills a steady share of the view
    Vec3   pivot_{};              // offset of the point looked at, view km
    bool   recentering_ = false;
    Vec3   ahead_{};              // horizontal reference direction, view space
    Vec3   lastUp_{ 0, 1, 0 }, lastDir_{ 0, 0, 1 };   // for flying along the view
};

}
