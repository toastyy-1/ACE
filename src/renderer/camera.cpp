#include "camera.hpp"
#include <algorithm>
#include <cmath>

namespace renderer {

namespace {

constexpr double kFov      = 60.0;    // deg
constexpr double kPadRange = 2.0e6;   // m, past this the pad camera hands back to ORBIT

double ease(double dt, double rate) { return 1.0 - std::exp(-dt * rate); }

Vec3 flatten(const Vec3& v, const Vec3& up) { return v - up * v.dot(up); }

double smooth(double lo, double hi, double x) {
    double t = std::clamp((x - lo) / (hi - lo), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

} // namespace

const char* CameraRig::Name() const {
    switch (mode_) {
        case ViewMode::Chase: return "CHASE";
        case ViewMode::Pad:   return "PAD";
        default:              return "ORBIT";
    }
}

double CameraRig::minDist(const CameraTarget& t) const { return std::max({ t.size, 2.0, t.blast * 2.2 }) * consts::M_TO_KM; }

void CameraRig::Retarget(const Vec3& from, const Vec3& to) {
    const Vec3 gap = ViewSpace::turn(from - to) * consts::M_TO_KM;
    pivot_ = gap.mag() < dist_ * 40.0 ? gap + pivot_ : Vec3{};
    recentering_ = true;
}

void CameraRig::Input(const FrameInput& in, double dt, const CameraTarget& tgt) {
    if (in.next_view) {
        mode_ = (ViewMode)(((int)mode_ + 1) % 3);
        if (mode_ == ViewMode::Pad && !tgt.has_pad) mode_ = ViewMode::Orbit;
        pivot_ = {};
        zoom_  = 1.0;
    }
    if (in.left_down) {
        yaw_  -= in.mouse_dx * 0.005;
        pitch_ = std::clamp(pitch_ + in.mouse_dy * 0.005, -1.5, 1.5);
    }
    if (in.wheel != 0.0f) {
        const double k = std::pow(0.9, in.wheel);
        if (mode_ == ViewMode::Pad) zoom_ = std::clamp(zoom_ * k, 0.2, 10.0);
        else                        dist_ *= k;
    }
    dist_ = std::clamp(dist_, minDist(tgt), planet::EARTH.radius_km() * 50.0);

    if (mode_ != ViewMode::Pad && (in.move_x != 0.0f || in.move_y != 0.0f || in.move_z != 0.0f)) {
        const Vec3   fwd   = lastDir_ * -1.0;
        const Vec3   right = fwd.cross(lastUp_).unit();
        const double step  = dist_ * (in.boost ? 4.0 : 1.0) * dt;
        pivot_ += (right * in.move_x + lastUp_ * in.move_y + fwd * in.move_z) * step;
        recentering_ = false;
    }
    if (in.recenter) recentering_ = true;
}

void CameraRig::heading(const CameraTarget& tgt, const Vec3& up, double dt) {
    // Carry last frame's direction along with the horizon, then ease it toward the
    // mode's reference. Nothing flips when the rocket passes over a pole.
    Vec3 want = flatten({ 0, 1, 0 }, up);
    if (mode_ == ViewMode::Chase) {
        const Vec3 track = flatten(ViewSpace::turn(tgt.air_v), up);
        want = track.mag() > 5.0 ? track : flatten(ViewSpace::turn(tgt.aim - tgt.r), up);
    }
    const double trust = want.mag();
    if (trust > 1e-6) want = want.unit();

    ahead_ = flatten(ahead_, up);
    if (ahead_.mag() < 1e-3) ahead_ = trust > 1e-6 ? want : flatten({ 1, 0, 0 }, up);
    ahead_ = ahead_.unit();
    if (trust < 1e-6) return;
    // Near a pole north swings fast, so follow it only as firmly as it is defined.
    const double firm = mode_ == ViewMode::Orbit ? std::min(1.0, trust * trust * 4.0) : 1.0;
    Vec3 next = ahead_ + (want - ahead_) * ease(dt, 4.0 * firm);
    if (next.mag() < 0.05) next = ahead_ + up.cross(ahead_) * 0.1;   // facing the other way: pick a side
    ahead_ = flatten(next, up).unit();
}

RCamera CameraRig::Update(const CameraTarget& tgt, const ViewSpace& view, double dt) {
    const Vec3   centre = view.km({ 0, 0, 0 });
    const double cmag   = centre.mag();
    const Vec3   up     = centre * (-1.0 / std::max(cmag, 1.0));

    if (cmag <= 1.0)   // no rockets: just the globe
        return { { 0, 0, (float)planet::EARTH.radius_km() * 3.5f }, { 0, 0, 0 }, { 0, 1, 0 }, (float)kFov };

    if (!framed_) {   // open on the rocket, looking across its path
        framed_ = true;
        dist_ = distNow_ = std::max(minDist(tgt) * 2.5, 0.002);
        const Vec3 north = flatten({ 0, 1, 0 }, up), aim = flatten(ViewSpace::turn(tgt.aim - tgt.r), up);
        if (aim.mag() > 1.0 && north.mag() > 1e-6)
            yaw_ = yawNow_ = consts::TAU / 4.0 + std::atan2(north.cross(aim).dot(up), north.dot(aim));
    }

    heading(tgt, up, dt);
    const double k = ease(dt, 16.0);
    yawNow_   += (yaw_ - yawNow_) * k;
    pitchNow_ += (pitch_ - pitchNow_) * k;
    distNow_  *= std::pow(dist_ / distNow_, ease(dt, 12.0));
    if (recentering_) {
        pivot_ *= std::exp(-dt * 7.0);
        if (pivot_.mag() < distNow_ * 1e-3) { pivot_ = {}; recentering_ = false; }
    }

    const Vec3 side = ahead_.cross(up);
    const Vec3 back = side * std::sin(yawNow_) - ahead_ * std::cos(yawNow_);

    if (mode_ == ViewMode::Pad) {
        const double range = (tgt.r - tgt.pad).mag();
        const Vec3   padUp = ViewSpace::turn(tgt.pad.unit());
        const Vec3   base  = view.km(tgt.pad) + padUp * 0.002;
        const Vec3   out   = flatten(back, padUp).unit();
        const Vec3   eye   = base + out * (tgt.size * 6.0 * consts::M_TO_KM);
        const Vec3   look  = eye * -1.0;   // the rocket is at the origin
        // Leave once the rocket is out of reach or has set below the horizon.
        const bool below = range > 1e5 && look.unit().dot(padUp) < -0.02;
        if (tgt.has_pad && range < kPadRange && !below) {
            const double fit = 2.0 * std::atan(std::max(tgt.size * 1.5, tgt.blast * 1.3) / (look.mag() * consts::KM_TO_M)) * consts::RAD_TO_DEG;
            lastUp_ = padUp;
            return { toF(eye), { 0, 0, 0 }, toF(padUp), (float)std::clamp(fit * zoom_, 0.02, 75.0) };
        }
        mode_ = ViewMode::Orbit;
    }

    const Vec3 dir = up * std::sin(pitchNow_) + back * std::cos(pitchNow_);
    Vec3 eye = pivot_ + dir * distNow_;
    // Stay above the ground.
    const Vec3   fromC = eye - centre;
    const double floor = planet::EARTH.radius_km() + 0.0015;
    if (fromC.mag() < floor) eye = centre + fromC.unit() * floor;

    // Far out the whole globe is in view, so turn the picture north up.
    Vec3 camUp = up;
    const double far = smooth(std::log(3e3), std::log(2e4), std::log(distNow_));
    if (far > 0.0) {
        camUp = up * (1.0 - far) + Vec3{ 0, 1, 0 } * far;
        if (camUp.unit().cross(dir).mag() < 0.05) camUp = up;
    }
    lastUp_  = up;
    lastDir_ = dir;
    return { toF(eye), toF(pivot_), toF(camUp.unit()), (float)kFov };
}

}
