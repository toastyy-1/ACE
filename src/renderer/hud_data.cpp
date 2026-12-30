#include "hud_data.hpp"
#include "proximity.hpp"
#include "rocket_frame.hpp"
#include "text.hpp"
#include <algorithm>
#include <cmath>

namespace renderer {

namespace {

double asinDeg(double x) { return std::asin(std::clamp(x, -1.0, 1.0)) * consts::RAD_TO_DEG; }

} // namespace

HudFrame buildHud(const Scene& s) {
    HudFrame h;
    for (const RocketSnapshot& r : s.rockets) {
        const FlightRecord& f = s.log.Of(r);
        h.rockets.push_back({ f.label, s.view.at(r.r), r.exploded, f.thrust, f.burning, f.lifted });
    }
    if (s.rockets.empty()) return h;
    h.primary = s.primary;

    const RocketSnapshot& r = s.rockets[s.primary];
    const FlightRecord&   f = s.log.Of(r);
    const Vec3 up = r.r.unit();
    h.record    = &f;
    h.met       = r.t;
    h.mass      = r.mass;
    h.fuel      = r.fuel;
    h.fuel_full = f.fuel_full;
    h.stage     = r.active_stage + 1;
    h.mach      = f.mach;
    h.q         = f.q;
    h.pos_km    = r.r * consts::M_TO_KM;
    h.alt_km    = altitudeOf(r.r) * consts::M_TO_KM;
    h.lat_deg   = asinDeg(up.z);
    h.lon_deg   = std::atan2(up.y, up.x) * consts::RAD_TO_DEG;
    h.speed     = airVelocity(r).mag();
    h.vspeed    = r.v.dot(up);
    h.accel     = r.a.mag();

    const Vec3& tgt = r.start.target_r_ecef;
    if (tgt.mag() > 1.0)
        h.target_range_km = std::atan2(up.cross(tgt).mag(), up.dot(tgt)) * planet::EARTH.radius_km();

    const Vec3 nozzle = rotate_by_quat(r.q_engine, { 0, 0, 1 });   // thrust axis, body frame
    h.pitch_deg    = asinDeg(rotate_by_quat(r.q_rocket, { 0, 0, 1 }).dot(up));
    h.gimbal_deg   = 2.0 * std::acos(std::clamp(r.q_engine.w, -1.0, 1.0)) * consts::RAD_TO_DEG;
    h.gimbal_x_deg = asinDeg(nozzle.x);
    h.gimbal_y_deg = asinDeg(nozzle.y);
    h.rates_dps    = r.w * consts::RAD_TO_DEG;

    if (const FinSet* fins = movingFins(r)) {
        for (int i = 0; i < fins->N; i++) h.delta_deg.push_back(fins->delta[i] * consts::RAD_TO_DEG);
        h.delta_max_deg = fins->delta_max * consts::RAD_TO_DEG;
    }
    return h;
}

void drawBasicHud(RenderBackend& b, const HudFrame& hud) {
    const int W = b.ScreenWidth(), H = b.ScreenHeight();
    const char* id = hud.primary >= 0 ? hud.rockets[hud.primary].label.c_str() : "--";

    if (hud.show_telemetry) {
        struct Row { std::string label, val; RColor c; };   // no value = section header
        std::vector<Row> rows = {
            { "MISSION", "", kSkyBlue },
            { "Target ID",  fmt("%s  (%d/%d)", id, hud.primary + 1, (int)hud.rockets.size()), kYellow },
            { "MET",        fmt("T+ %7.1f s", hud.met), kWhite },
            { "VEHICLE", "", kSkyBlue },
            { "Stage",      fmt("%d", hud.stage), kWhite },
            { "Mass",       fmt("%8.1f kg", hud.mass), kWhite },
            { "Propellant", fmt("%8.1f kg", hud.fuel), hud.fuel < 50.0 ? kRed : kGreen },
            { "ECEF POSITION (km)", "", kSkyBlue },
            { "X",          fmt("%+12.3f", hud.pos_km.x), kWhite },
            { "Y",          fmt("%+12.3f", hud.pos_km.y), kWhite },
            { "Z",          fmt("%+12.3f", hud.pos_km.z), kWhite },
            { "ALT",        fmt("%+12.3f", hud.alt_km), kWhite },
            { "FLIGHT", "", kSkyBlue },
            { "Speed",      fmt("%12.3f m/s", hud.speed), kWhite },
            { "Accel",      fmt("%12.6f m/s^2", hud.accel), kWhite },
            { "Mach",       fmt("%8.2f", hud.mach), kWhite },
            { "ATTITUDE", "", kSkyBlue },
            { "Pitch",      fmt("%+8.2f deg", hud.pitch_deg), kWhite },
            { "Gimbal",     fmt("%8.2f deg", hud.gimbal_deg), hud.gimbal_deg > 5.0 ? kOrange : kWhite },
            { "Roll rate",  fmt("%+8.2f d/s", hud.rates_dps.z), kWhite },
            { "Pitch rate", fmt("%+8.2f d/s", hud.rates_dps.x), kWhite },
            { "Yaw rate",   fmt("%+8.2f d/s", hud.rates_dps.y), kWhite },
        };
        if (hud.show_fins && !hud.delta_deg.empty()) {
            rows.push_back({ "FINS", "", kSkyBlue });
            for (size_t i = 0; i < hud.delta_deg.size(); ++i)
                rows.push_back({ fmt("Fin %zu", i), fmt("%+8.2f deg", hud.delta_deg[i]), kWhite });
        }
        if (hud.target) {
            rows.push_back({ fmt("TARGET %s", hud.target->label.c_str()), "", kSkyBlue });
            for (const TargetRow& t : targetRows(*hud.target)) rows.push_back({ t.caption, t.value, t.caution ? kOrange : kWhite });
        }
        const int fs = 16, lh = 18, panelW = 340;
        int h = 20;
        for (const Row& r : rows) h += r.val.empty() ? lh + 6 : lh;
        b.DrawRect(0, 0, panelW, h, { 0, 0, 0, 140 });
        b.DrawRectLines(0, 0, panelW, h, { 102, 191, 255, 76 });
        int y = 12;
        for (const Row& r : rows) {
            const bool header = r.val.empty();
            if (header) y += 4;
            b.DrawText(r.label.c_str(), 10, y, fs, header ? kSkyBlue : kGray);
            if (!header) b.DrawText(r.val.c_str(), 165, y, fs, r.c);
            y += header ? lh + 2 : lh;
        }
        b.DrawFPS(panelW + 10, 12);
    }

    if (hud.show_labels) {
        for (size_t i = 0; i < hud.rockets.size(); ++i) {
            if ((int)i == hud.primary) continue;
            const ScreenPoint sp = b.WorldToScreen(hud.rockets[i].view_pos);
            if (!sp.visible || sp.x < 0 || sp.x > (float)W || sp.y < 0 || sp.y > (float)H) continue;
            b.DrawText(hud.rockets[i].label.c_str(), (int)sp.x + 8, (int)sp.y - 24, 18, kWhite);
        }
    }

    int y = H - 16 * ((int)hud.toggles.size() + 1) - 8;
    for (const HudFrame::Toggle& t : hud.toggles) {
        b.DrawText(fmt("%d  %s", t.key, t.name), 10, y, 14, t.on ? kLime : kGray);
        y += 16;
    }
    b.DrawText(fmt("V  %s", hud.view_name), 10, y, 14, kLime);
}

}
