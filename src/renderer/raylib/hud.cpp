#include "hud.hpp"
#include "theme.hpp"
#include "../proximity.hpp"
#include "../text.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>

namespace renderer {

namespace {

// Condensed sans with Greek for the rocket IDs. Relative to the repo root.
const char* kFontPath = "src/renderer/assets/NotoSans-SemiCondensedSemiBold.ttf";
// Every size the HUD draws at, each baked at 1:1 so glyphs land on whole pixels.
// raylib sizes a font by its full line height, so these read about three
// quarters as big as the same number in points.
const int kSizes[] = { 18, 20, 24, 30 };

constexpr int kMargin = 16;   // gap to the screen edge
constexpr int kInset  = 12;   // text inset inside a box
constexpr int kRow    = 30;   // data row height
constexpr int kCap    = 20;   // caption text size
constexpr int kVal    = 24;   // value text size
constexpr int kKeysH  = 36;   // soft-key strip along the bottom
constexpr int kSideW  = 290;  // boxes down the right edge

inline Color rl(RColor c) { return { c.r, c.g, c.b, c.a }; }

// "00:01:23"
std::string clock(double t) {
    t = std::max(0.0, t);
    int s = (int)t;
    return fmt("%02d:%02d:%02d", s / 3600, (s / 60) % 60, s % 60);
}

std::vector<int> codepointSet() {
    std::vector<int> cp;
    for (int c = 32; c <= 126; ++c) cp.push_back(c);
    for (int c = 0x0370; c <= 0x03FF; ++c) cp.push_back(c);   // Greek, for the rocket IDs
    cp.push_back(0x00B0);                                      // °
    cp.push_back(0x00B1);                                      // ±
    return cp;
}

void diamond(float x, float y, float s, RColor c) {
    DrawLineV({ x, y - s }, { x + s, y }, rl(c));
    DrawLineV({ x + s, y }, { x, y + s }, rl(c));
    DrawLineV({ x, y + s }, { x - s, y }, rl(c));
    DrawLineV({ x - s, y }, { x, y - s }, rl(c));
}

} // namespace

// --- setup -------------------------------------------------------------------

void DisplayHud::Init() {
    std::vector<int> cp = codepointSet();
    for (int size : kSizes) {
        Face f;
        f.size = size;
        f.font = LoadFontEx(kFontPath, size, cp.data(), (int)cp.size());
        if (f.font.texture.id == 0 || f.font.glyphCount == 0) f.font = GetFontDefault();
        SetTextureFilter(f.font.texture, TEXTURE_FILTER_POINT);
        faces_.push_back(f);
    }
}

void DisplayHud::Shutdown() {
    for (Face& f : faces_)
        if (f.font.texture.id != GetFontDefault().texture.id) UnloadFont(f.font);
    faces_.clear();
}

const DisplayHud::Face& DisplayHud::face(int size) const {
    const Face* best = &faces_.front();
    for (const Face& f : faces_)
        if (std::abs(f.size - size) < std::abs(best->size - size)) best = &f;
    return *best;
}

void DisplayHud::Text(const char* s, int x, int y, int size, RColor c) const {
    const Face& f = face(size);
    DrawTextEx(f.font, s, { (float)x, (float)y }, (float)f.size, 0.0f, rl(c));
}

int DisplayHud::width(const char* s, int size) const {
    const Face& f = face(size);
    return (int)std::ceil(MeasureTextEx(f.font, s, (float)f.size, 0.0f).x);
}

// --- drawing -----------------------------------------------------------------

void DisplayHud::Draw(const HudFrame& hud, const HudView& v) {
    // Sim time per wall second, refreshed twice a second.
    if (rateWall_ < 0.0 || v.now - rateWall_ >= 0.5) {
        if (rateWall_ >= 0.0) rate_ = (hud.met - rateMet_) / (v.now - rateWall_);
        rateMet_ = hud.met;
        rateWall_ = v.now;
    }

    worldLabels(v);
    if (hud.show_labels) markers(hud, v);
    if (v.haveHeading) heading(v);
    if (hud.show_telemetry) {
        flightData(hud);
        events(hud, v);
        profile(hud, v);
        gimbal(hud, v);
        target(hud, v);
    }
    if (hud.show_fins) fins(hud, v);
    corner(hud, v);
    softKeys(hud, v);
}

void DisplayHud::box(int x, int y, int w, int h, const char* title) const {
    DrawRectangle(x, y, w, h, BLACK);
    DrawRectangleLines(x, y, w, h, rl(theme::kBorder));
    if (title) Text(title, x + kInset, y + 8, kCap, theme::kSelect);
}

void DisplayHud::heading(const HudView& v) const {
    // Boxed heading readout over a tape of ±45 deg, like a nav display's TRK box.
    const int cx = v.width / 2, top = kMargin;
    const char* val = fmt("%03d", (int)std::lround(v.headingDeg) % 360);
    const int vw = width(val, 30), bw = vw + 16;
    Text("HDG", cx - bw / 2 - 8 - width("HDG", kCap), top + 7, kCap, theme::kSelect);
    DrawRectangleLines(cx - bw / 2, top, bw, 34, rl(theme::kPrimary));
    Text(val, cx - vw / 2, top + 2, 30, theme::kPrimary);

    const int   w = 480, line = top + 44;
    const float ppd = w / 90.0f;
    const double h = v.headingDeg;
    DrawLine(cx - w / 2, line, cx + w / 2, line, rl(theme::kBorder));
    for (int deg = (int)std::floor((h - 45.0) / 5.0) * 5; deg <= h + 45.0; deg += 5) {
        float x = cx + (float)(deg - h) * ppd;
        if (x < cx - w / 2 || x > cx + w / 2) continue;
        int d = ((deg % 360) + 360) % 360;
        DrawLine((int)x, line, (int)x, line + (d % 10 == 0 ? 10 : 5), rl(theme::kPrimary));
        if (d % 30 == 0) {
            const char* cardinal[4] = { "N", "E", "S", "W" };
            const char* s = d % 90 == 0 ? cardinal[d / 90] : fmt("%d", d / 10);
            Text(s, (int)x - width(s, 18) / 2, line + 12, 18, theme::kPrimary);
        }
    }
    // Lubber line: where the camera points.
    DrawTriangle({ (float)cx, (float)line }, { (float)cx - 6, (float)line - 8 },
                 { (float)cx + 6, (float)line - 8 }, rl(theme::kPrimary));
}

void DisplayHud::flightData(const HudFrame& hud) const {
    const bool live = hud.primary >= 0;
    const HudRocket* p = live ? &hud.rockets[hud.primary] : nullptr;

    const char* state = "--";
    RColor stateC = theme::kInactive;
    if (live) {
        if (p->exploded)      { state = "LOST";  stateC = theme::kWarn; }
        else if (p->burning)  { state = "BURN";  stateC = theme::kActive; }
        else if (!p->lifted)  { state = "PAD";   stateC = theme::kPrimary; }
        else                  { state = "COAST"; stateC = theme::kPrimary; }
    }

    // Rows are collected first to size the box, then drawn. An empty caption
    // is a gap between groups.
    struct Row { const char* caption; std::string value; RColor color; };
    std::vector<Row> rows;
    auto row = [&](const char* c, const std::string& val, RColor col = theme::kPrimary) {
        rows.push_back({ c, val, col });
    };
    auto gap = [&]() { rows.push_back({ "", "", theme::kPrimary }); };

    row("VEH",   live ? fmt("%s  %d/%zu", p->label.c_str(), hud.primary + 1, hud.rockets.size()) : "--");
    row("MET",   clock(hud.met));
    row("STATE", state, stateC);
    row("STAGE", live ? fmt("%d", hud.stage) : "--");
    gap();
    row("ALT",   fmt("%.3f KM", hud.alt_km));
    row("VEL",   fmt("%.1f M/S", hud.speed));
    row("V/S",   fmt("%+.1f M/S", hud.vspeed));
    row("MACH",  hud.mach > 0.005 ? fmt("%.2f", hud.mach) : "--");
    row("Q",     fmt("%.1f KPA", hud.q / 1e3));
    row("ACC",   fmt("%.2f G", hud.accel / 9.80665));
    row("PITCH", fmt("%+.2f°", hud.pitch_deg));
    gap();
    row("ROLL RATE",  fmt("%+.2f °/S", hud.rates_dps.z));
    row("PITCH RATE", fmt("%+.2f °/S", hud.rates_dps.x));
    row("YAW RATE",   fmt("%+.2f °/S", hud.rates_dps.y));
    gap();
    row("LAT",   fmt("%.4f° %c", std::fabs(hud.lat_deg), hud.lat_deg >= 0 ? 'N' : 'S'));
    row("LON",   fmt("%.4f° %c", std::fabs(hud.lon_deg), hud.lon_deg >= 0 ? 'E' : 'W'));
    if (!hud.has_target_vehicle) row("TGT", fmt("%.1f KM", hud.target_range_km), theme::kRoute);
    gap();
    row("ECEF X", fmt("%+.3f KM", hud.pos_km.x));
    row("ECEF Y", fmt("%+.3f KM", hud.pos_km.y));
    row("ECEF Z", fmt("%+.3f KM", hud.pos_km.z));

    // Two columns: captions left-aligned, values right-aligned. The value
    // column is sized for the widest value it shows, so the box doesn't
    // change width as the numbers do.
    int capW = std::max(width("PROP", kCap), width("THR", kCap));
    for (const Row& r : rows) capW = std::max(capW, width(r.caption, kCap));
    const int valW = width("+00000.000 KM", kVal);
    const int w    = kInset + capW + 24 + valW + kInset;
    const int gauges = 2;
    int h = kInset;
    for (const Row& r : rows) h += r.caption[0] ? kRow : kRow / 2;
    h += kRow / 2 + gauges * kRow + kInset;

    const int x = kMargin, y = kMargin;
    const int left = x + kInset, right = x + w - kInset, valX = right - valW;
    box(x, y, w, h, nullptr);

    // Captions sit on the same baseline as their (larger) values.
    const int capDy = kVal - kCap;
    // A gap between groups gets a thin divider across the box.
    auto divider = [&](int ty) {
        DrawLine(left, ty + kRow / 4, right, ty + kRow / 4, rl(theme::kBorder));
    };

    int ty = y + kInset;
    for (const Row& r : rows) {
        if (!r.caption[0]) { divider(ty); ty += kRow / 2; continue; }
        Text(r.caption, left, ty + capDy, kCap, theme::kSelect);
        Text(r.value.c_str(), right - width(r.value.c_str(), kVal), ty, kVal, r.color);
        ty += kRow;
    }
    divider(ty);
    ty += kRow / 2;

    // Bar gauges in the value column: outlined, filled to the level, with the
    // percentage right-aligned like the values above.
    const int pctW = width("100%", kVal);
    auto gauge = [&](const char* caption, float frac, RColor fill) {
        frac = std::clamp(frac, 0.0f, 1.0f);
        const char* pct = fmt("%d%%", (int)std::lround(frac * 100.0f));
        Text(caption, left, ty + capDy, kCap, theme::kSelect);
        Text(pct, right - width(pct, kVal), ty, kVal, theme::kPrimary);
        const int bx = valX, bw = right - pctW - 12 - bx, by = ty + 5, bh = 16;
        DrawRectangleLines(bx, by, bw, bh, rl(theme::kPrimary));
        DrawRectangle(bx + 2, by + 2, (int)((bw - 4) * frac), bh - 4, rl(fill));
        ty += kRow;
    };
    float prop = hud.fuel_full > 0.0 ? (float)(hud.fuel / hud.fuel_full) : 0.0f;
    gauge("PROP", prop, prop < 0.05f ? theme::kWarn : (prop < 0.15f ? theme::kCaution : theme::kActive));
    gauge("THR",  live ? p->thrust : 0.0f, theme::kActive);
}

void DisplayHud::events(const HudFrame& hud, const HudView& v) const {
    // The latest moments of the selected flight, newest at the bottom.
    if (!hud.record || hud.record->events.empty()) return;
    const std::vector<FlightEvent>& ev = hud.record->events;
    const size_t shown = std::min<size_t>(ev.size(), 9);
    const int row = 25, x = v.width - kMargin - kSideW, y = kMargin + 74;
    const int h = 36 + (int)shown * row + 8;
    if (y + h > v.height - kKeysH - 2 * kMargin - 290) return;   // no room on a short window
    box(x, y, kSideW, h, "EVENTS");
    for (size_t i = 0; i < shown; ++i) {
        const FlightEvent& e = ev[ev.size() - shown + i];
        const bool lost = hud.rockets[hud.primary].exploded && (e.text == "VEHICLE LOST" || e.text == "COLLISION");
        const int ty = y + 36 + (int)i * row;
        Text(clock(e.t).c_str(), x + kInset, ty, kCap, theme::kInactive);
        Text(e.text.c_str(), x + kInset + 80, ty, kCap, lost ? theme::kWarn : theme::kPrimary);
    }
}

void DisplayHud::profile(const HudFrame& hud, const HudView& v) const {
    // Altitude against downrange distance, each axis scaled to fit.
    if (!hud.record || hud.record->profile.size() < 2) return;
    const std::vector<ProfilePoint>& pts = hud.record->profile;
    const int w = kSideW, h = 190;
    const int x = v.width - kMargin - w, y = v.height - kKeysH - kMargin - 290 - 12 - h;
    if (y < kMargin + 74 + 36 + 9 * 25 + 8 + 12) return;
    box(x, y, w, h, "PROFILE");

    float maxR = 0.1f, maxA = 0.1f;
    for (const ProfilePoint& p : pts) { maxR = std::max(maxR, p.range_km); maxA = std::max(maxA, p.alt_km); }
    const char* top = fmt("%.*f KM", maxA < 10.0f ? 1 : 0, maxA);
    Text(top, x + w - kInset - width(top, kCap), y + 8, kCap, theme::kInactive);
    const char* end = fmt("%.*f KM", maxR < 10.0f ? 1 : 0, maxR);
    Text(end, x + w - kInset - width(end, 18), y + h - 24, 18, theme::kInactive);

    const float px = (float)(x + kInset), pw = (float)(w - 2 * kInset);
    const float py = (float)(y + h - 28), ph = (float)(h - 70);
    DrawLineV({ px, py }, { px + pw, py }, rl(theme::kBorder));
    DrawLineV({ px, py }, { px, py - ph }, rl(theme::kBorder));
    auto at = [&](const ProfilePoint& p) { return Vector2{ px + pw * p.range_km / maxR, py - ph * std::max(p.alt_km, 0.0f) / maxA }; };
    for (size_t i = 1; i < pts.size(); ++i) DrawLineV(at(pts[i - 1]), at(pts[i]), rl(theme::kSelect));
    const Vector2 now = at(pts.back());
    diamond(now.x, now.y, 5.0f, theme::kPrimary);
}

void DisplayHud::gimbal(const HudFrame& hud, const HudView& v) const {
    // Nozzle deflection on a two-axis indicator; the ring is the scale.
    const int w = kSideW, h = 290;
    const int x = v.width - kMargin - w, y = v.height - kKeysH - kMargin - h;
    box(x, y, w, h, "GIMBAL");

    const float gx = (float)hud.gimbal_x_deg, gy = (float)hud.gimbal_y_deg;
    const float mag = std::sqrt(gx * gx + gy * gy);
    const float range = mag > 10.0f ? 20.0f : (mag > 5.0f ? 10.0f : 5.0f);
    const char* rs = fmt("%.0f°", range);
    Text(rs, x + w - kInset - width(rs, kCap), y + 8, kCap, theme::kInactive);

    const int   cx = x + w / 2, cy = y + 40 + 92;
    const float r = 84.0f, ppd = r / range;
    DrawLine(cx - (int)r, cy, cx + (int)r, cy, rl(theme::kBorder));
    DrawLine(cx, cy - (int)r, cx, cy + (int)r, rl(theme::kBorder));
    DrawCircleLines(cx, cy, r * 0.5f, rl(theme::kBorder));
    DrawCircleLines(cx, cy, r, rl(theme::kPrimary));

    RColor c = mag > 0.8f * range ? theme::kCaution : theme::kActive;
    diamond(cx + gx * ppd, cy - gy * ppd, 7.0f, c);

    const int ty = y + h - kInset - kVal - 2, capDy = kVal - kCap;
    const char* xs = fmt("%+.2f°", gx);
    const char* ys = fmt("%+.2f°", gy);
    Text("X", x + kInset, ty + capDy, kCap, theme::kSelect);
    Text(xs, x + kInset + 20, ty, kVal, theme::kPrimary);
    Text(ys, x + w - kInset - width(ys, kVal), ty, kVal, theme::kPrimary);
    Text("Y", x + w - kInset - width(ys, kVal) - 20, ty + capDy, kCap, theme::kSelect);
}

void DisplayHud::fins(const HudFrame& hud, const HudView& v) const {
    // One bar per fin, filled from the centre; the ends are delta_max.
    if (hud.delta_deg.empty()) return;
    const int w = kSideW, h = 40 + (int)hud.delta_deg.size() * kRow + kInset;
    const int x = v.width - kMargin - 2 * w - 12, y = v.height - kKeysH - kMargin - h;
    box(x, y, w, h, "FINS");
    const char* range = fmt("±%g°", hud.delta_max_deg);
    Text(range, x + w - kInset - width(range, kCap), y + 8, kCap, theme::kInactive);

    const int left = x + kInset, right = x + w - kInset;
    const int bx = left + 28, bw = right - width("+00.00°", kVal) - 12 - bx, bh = 16;
    const float mid = bx + bw * 0.5f, half = bw * 0.5f - 2;
    int ty = y + 40;
    for (size_t i = 0; i < hud.delta_deg.size(); ++i) {
        const double delta = hud.delta_deg[i];
        const float  frac  = (float)std::clamp(delta / hud.delta_max_deg, -1.0, 1.0);
        const int    by    = ty + 5;
        Text(fmt("%zu", i), left, ty + kVal - kCap, kCap, theme::kSelect);
        DrawRectangleLines(bx, by, bw, bh, rl(theme::kPrimary));
        DrawRectangleRec({ frac < 0 ? mid + half * frac : mid, by + 2.0f, half * std::fabs(frac), bh - 4.0f },
                         rl(std::fabs(frac) > 0.99f ? theme::kCaution : theme::kActive));
        DrawLine((int)mid, by - 3, (int)mid, by + bh + 3, rl(theme::kPrimary));
        const char* val = fmt("%+.2f°", delta);
        Text(val, right - width(val, kVal), ty, kVal, theme::kPrimary);
        ty += kRow;
    }
}

void DisplayHud::target(const HudFrame& hud, const HudView& v) const {
    if (!hud.target) return;
    const HudTarget& t = *hud.target;
    const std::vector<TargetRow> rows = targetRows(t);
    const int w = kSideW, x = v.width - kMargin - 2 * w - 12, y = kMargin + 74;
    const int dial = 212, text = 40 + (int)rows.size() * kRow + kInset;

    // The dial goes first when it would run into the fins below.
    int bottom = v.height - kKeysH - kMargin;
    if (hud.show_fins && !hud.delta_deg.empty()) bottom -= 40 + (int)hud.delta_deg.size() * kRow + kInset + 12;
    const bool showDial = t.docking && y + text + dial <= bottom;
    box(x, y, w, text + (showDial ? dial : 0), "TARGET");
    Text(t.label.c_str(), x + w - kInset - width(t.label.c_str(), kCap), y + 8, kCap, theme::kPrimary);

    int ty = y + 40;
    for (const TargetRow& r : rows) {
        Text(r.caption, x + kInset, ty + kVal - kCap, kCap, theme::kSelect);
        Text(r.value.c_str(), x + w - kInset - width(r.value.c_str(), kVal), ty, kVal,
             r.caution ? theme::kCaution : theme::kPrimary);
        ty += kRow;
    }
    if (!showDial) return;

    // Which way to go, on the same body axes as the gimbal: the diamond is the
    // target's docking axis, the cross is where the nose should point.
    const int   cx = x + w / 2, cy = ty + 14 + 84;
    const float r = 84.0f;
    DrawLine(cx - (int)r, cy, cx + (int)r, cy, rl(theme::kBorder));
    DrawLine(cx, cy - (int)r, cx, cy + (int)r, rl(theme::kBorder));
    DrawCircleLines(cx, cy, r * 0.5f, rl(theme::kBorder));
    DrawCircleLines(cx, cy, r, rl(theme::kPrimary));

    const double offR   = t.offset < 1.0 ? 1.0 : t.offset < 10.0 ? 10.0 : t.offset < 100.0 ? 100.0 : 1000.0;
    const double alignR = t.align_deg < 5.0 ? 5.0 : t.align_deg < 20.0 ? 20.0 : 180.0;
    const char* os = fmt("%.0f M", offR);
    const char* as = fmt("%.0f°", alignR);
    Text(os, x + kInset, cy + (int)r - 8, kCap, theme::kActive);
    Text(as, x + w - kInset - width(as, kCap), cy + (int)r - 8, kCap, theme::kRoute);

    const float ax = cx + r * (float)(t.align_x_deg / alignR), ay = cy - r * (float)(t.align_y_deg / alignR);
    DrawLineV({ ax - 8, ay }, { ax + 8, ay }, rl(theme::kRoute));
    DrawLineV({ ax, ay - 8 }, { ax, ay + 8 }, rl(theme::kRoute));
    diamond(cx + r * (float)std::clamp(t.offset_x / offR, -1.0, 1.0), cy - r * (float)std::clamp(t.offset_y / offR, -1.0, 1.0), 7.0f, theme::kActive);
}

void DisplayHud::softKeys(const HudFrame& hud, const HudView& v) const {
    // Labels along the bottom edge, one per number key; the ones switched on
    // are boxed.
    const int y = v.height - kKeysH;
    DrawRectangle(0, y, v.width, kKeysH, BLACK);
    DrawLine(0, y, v.width, y, rl(theme::kBorder));

    // Keys start on the screen margin, flush with the data block above them.
    const int gap = 10, n = std::max<int>((int)hud.toggles.size(), 1);
    const int key = std::min(136, (v.width - 2 * kMargin - (n - 1) * gap) / n);   // narrower on a small window
    int x = kMargin;
    for (const HudFrame::Toggle& t : hud.toggles) {
        std::string name = std::to_string(t.key) + " " + t.name;
        for (char& ch : name) ch = (char)std::toupper((unsigned char)ch);
        if (t.on) DrawRectangleLines(x, y + 4, key, kKeysH - 8, rl(theme::kPrimary));
        Text(name.c_str(), x + (key - width(name.c_str(), kCap)) / 2, y + 6, kCap,
             t.on ? theme::kPrimary : theme::kInactive);
        x += key + gap;
    }
    const char* hints = "V VIEW    TAB NEXT    F CENTER    WASD/QE MOVE    WHEEL ZOOM";
    if (x + width(hints, kCap) + kMargin < v.width) Text(hints, v.width - kMargin - width(hints, kCap), y + 6, kCap, theme::kInactive);
}

void DisplayHud::corner(const HudFrame& hud, const HudView& v) {
    const char* s = fmt("%s     SIM x%.1f     %d FPS", hud.view_name, rate_, v.fps);
    Text(s, v.width - kMargin - width(s, kCap), kMargin, kCap, theme::kInactive);
    // A lost vehicle gets a red caution tile, like a warning annunciator.
    if (hud.primary >= 0 && hud.rockets[hud.primary].exploded) {
        const char* lost = "VEHICLE LOST";
        int w = width(lost, kVal) + 20;
        int x = v.width - kMargin - w, y = kMargin + 30;
        DrawRectangle(x, y, w, 34, rl(theme::kWarn));
        Text(lost, x + 10, y + 5, kVal, kBlack);
    }
}

void DisplayHud::markers(const HudFrame& hud, const HudView& v) const {
    // The other vehicles: a diamond and their ID. The selected one is at the
    // centre of the view and named in the data block.
    for (size_t i = 0; i < hud.rockets.size(); ++i) {
        if ((int)i == hud.primary) continue;
        const HudRocket& r = hud.rockets[i];
        ScreenPoint sp = v.project(r.view_pos);
        if (!sp.visible || sp.x < 0 || sp.y < 0 || sp.x > v.width || sp.y > v.height - kKeysH) continue;
        if (r.exploded) {
            DrawLineV({ sp.x - 5, sp.y - 5 }, { sp.x + 5, sp.y + 5 }, rl(theme::kWarn));
            DrawLineV({ sp.x - 5, sp.y + 5 }, { sp.x + 5, sp.y - 5 }, rl(theme::kWarn));
            Text(r.label.c_str(), (int)sp.x + 9, (int)sp.y - 22, kCap, theme::kWarn);
            continue;
        }
        diamond(sp.x, sp.y, 5.0f, theme::kPrimary);
        Text(r.label.c_str(), (int)sp.x + 9, (int)sp.y - 22, kCap, theme::kPrimary);
    }
}

void DisplayHud::worldLabels(const HudView& v) const {
    if (!v.labels) return;
    std::vector<Rectangle> placed;
    for (const WorldLabel& l : *v.labels) {
        ScreenPoint sp = v.project(l.pos);
        if (!sp.visible) continue;
        int w = width(l.text.c_str(), kCap);
        int x = l.left ? (int)sp.x - 8 - w : (int)sp.x + 8, y = (int)sp.y - 10;
        if (x + w < 0 || x > v.width || y < 0 || y > v.height - kKeysH) continue;
        // Slide down past any label already there.
        Rectangle box = { (float)(x - 3), (float)(y - 1), (float)(w + 6), (float)(kCap + 2) };
        for (size_t i = 0; i < placed.size(); ++i)
            if (CheckCollisionRecs(box, placed[i])) { box.y = placed[i].y + placed[i].height + 2; i = (size_t)-1; }
        placed.push_back(box);
        y = (int)box.y + 1;
        DrawRectangleRec(box, BLACK);   // keeps it legible over the grid
        Text(l.text.c_str(), x, y, kCap, l.color);
    }
}

}
