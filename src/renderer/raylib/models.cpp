#include "models.hpp"
#include "theme.hpp"
#include "../geometry.hpp"
#include "../../sim_constants.hpp"
#include <cmath>

namespace renderer {

namespace {

constexpr int kSides = 16;   // hull/bell facets: 16 longerons read cleanly as wire

// cm_dist moves as propellant burns. The hull is built nose-at-origin and slid
// into place per frame, so it isn't part of the cache key.
bool sameDims(const RocketDims& a, const RocketDims& b) {
    return a.length == b.length && a.radius == b.radius && a.engine_dist == b.engine_dist &&
           a.nose_length == b.nose_length && a.sections == b.sections;
}

float clamp01(float x) { return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x); }

RVec3 along(const RVec3& p, const RVec3& dir, double metres) {
    float k = (float)(metres * consts::M_TO_KM);
    return { p.x + dir.x * k, p.y + dir.y * k, p.z + dir.z * k };
}

// Two unit vectors square to `d` and each other.
void basis(const RVec3& d, RVec3& u, RVec3& v) {
    u = rmath::normalize(rmath::cross(d, std::fabs(d.y) < 0.9f ? RVec3{ 0, 1, 0 } : RVec3{ 1, 0, 0 }));
    v = rmath::cross(d, u);
}

// Repeatable noise in [0,1).
float hash(int i, int salt) {
    float x = sinf((float)i * 127.1f + (float)salt * 311.7f) * 43758.547f;
    return x - floorf(x);
}

RColor mix(RColor a, RColor b, float t) {
    auto m = [t](unsigned char p, unsigned char q) { return (unsigned char)(p + (q - p) * t); };
    return { m(a.r, b.r), m(a.g, b.g), m(a.b, b.b), m(a.a, b.a) };
}

RColor faded(RColor c, float alpha) { c.a = (unsigned char)(clamp01(alpha) * 255.0f); return c; }

RVec3 unit(const RVec3& v) { return rmath::normalize(v); }

// Additive, see-through, no depth write: plume and explosion layers.
Material glow(RColor c, float alpha) {
    Material m;
    m.color       = { c.r, c.g, c.b, (unsigned char)(clamp01(alpha) * 255.0f) };
    m.blend       = BlendMode::Additive;
    m.depth_write = false;
    return m;
}

} // namespace

void RocketModel::Ensure(RenderBackend& b, const RocketDims& dims) {
    if (diamond_ == 0) {   // first use: the dimension-independent meshes
        diamond_ = b.CreateMesh(geom::buildSphere(1.0f, 2, 4));
        shell_   = b.CreateMesh(geom::buildSphere(1.0f, 8, 12));
    }
    if (hull_ != 0 && sameDims(dims_, dims)) { dims_ = dims; return; }
    for (const HullBell& e : cache_) {
        if (sameDims(e.dims, dims)) { hull_ = e.hull; bell_ = e.bell; fins_ = e.fins; dims_ = dims; return; }
    }
    HullBell e = buildHullBell(b, dims);
    cache_.push_back(e);
    hull_ = e.hull; bell_ = e.bell; fins_ = e.fins; dims_ = dims;
}

RocketModel::HullBell RocketModel::buildHullBell(RenderBackend& b, const RocketDims& d) const {
    const RColor kBody = theme::kPrimary;        // hull
    const RColor kNose = theme::kPrimary;        // nose
    const RColor kTrim = theme::kSelect;         // collar
    const RColor kBell = { 190, 190, 190, 255 }; // nozzle

    // Body frame: +Z = nose, tip at the origin. The nose is the sim's nosecone,
    // sitting on top of the stack (L doesn't include it), so it keeps its size
    // across staging, even when only a short payload stage is left under it.
    const float noseLen   = (float)d.nose_length;
    const float nose_base = -noseLen;

    // The stages left, each in its own shape, stacked down from the nose. A plain
    // cylinder of the widest radius stands in if the shapes aren't given.
    std::vector<HullSection> stack = d.sections;
    if (stack.empty()) stack.push_back({ HullSection::Cylinder, d.radius, d.length });

    Mesh hull;
    float top = nose_base;
    for (size_t i = stack.size(); i-- > 0;) {
        const float r = (float)stack[i].radius, len = (float)stack[i].length, bot = top - len;
        if (stack[i].kind == HullSection::Cone) {
            geom::appendFrustum(hull, bot, top, r, 0.0f, kSides, kBody, true, false);
        } else if (stack[i].kind == HullSection::Sphere) {
            std::vector<RVec3> arc;   // pole to pole
            for (int k = 0; k <= 8; ++k) {
                float a = (float)consts::TAU * k / 16;
                arc.push_back({ bot + len * 0.5f * (1.0f - cosf(a)), r * sinf(a), 0 });
            }
            geom::appendRevolve(hull, arc, kSides, kBody, false);
        } else {
            // Barrel in stacked sections, so the wire shows ring frames about every
            // three diameters, capped at both ends so the stage joints show.
            int rings = (int)lroundf(len / (r * 6.0f));
            rings = rings < 1 ? 1 : (rings > 8 ? 8 : rings);
            for (int k = 0; k < rings; ++k)
                geom::appendFrustum(hull, bot + len * k / rings, bot + len * (k + 1) / rings, r, r,
                                    kSides, kBody, k == 0, k == rings - 1);
        }
        top = bot;
    }

    // Thin collar where the nose meets the stack, then the nose: a cone with
    // straight sides to a sharp tip, as wide as the top stage.
    if (noseLen > 0.0f) {
        const float radius = (float)stack.back().radius;
        geom::appendFrustum(hull, nose_base - radius * 0.18f, nose_base, radius * 1.03f, radius,
                            kSides, kTrim, false, false);
        geom::appendFrustum(hull, nose_base, 0.0f, radius, 0.0f, kSides, kNose, false, false);
    }

    MeshHandle hullH = b.CreateMesh(hull);

    // Engine bell in the gimbal-pivot frame: throat at z=0, flaring to the exit
    // bell_length down. Open at both ends.
    Mesh bell;
    std::vector<RVec3> bp;
    const int BS = 4;
    const float rT = (float)stack.front().radius * 0.4f, rE = (float)stack.front().radius * 1.15f;
    for (int i = BS; i >= 0; --i) {   // exit -> throat, so z increases
        float u = (float)i / BS;
        bp.push_back({ -(float)d.bell_length * u, rT + (rE - rT) * powf(u, 1.5f), 0 });
    }
    geom::appendRevolve(bell, bp, kSides, kBell, /*capBase=*/false);
    MeshHandle bellH = b.CreateMesh(bell);

    std::vector<MeshHandle> fins;
    for (const HullSection& s : d.sections) fins.push_back(s.fins.s > 0 ? b.CreateMesh(geom::buildFin(s.fins, kBody)) : 0);

    return { d, hullH, bellH, fins };
}

void RocketModel::Draw(RenderBackend& b, const RocketFrame& f) const {
    // Destroyed: the explosion replaces the intact hull + plume entirely.
    if (f.exploded) { drawDetonation(b, f); return; }

    // The hull mesh is built nose-at-origin; cm_dist is measured from the top of
    // the stack, below the nosecone, so slide it down by both to land the CoM at
    // st.r (which f.hull maps to the mesh origin).
    RMat4 hullM = rmath::mul(f.hull, rmath::translate({ 0, 0, (float)(f.dims.cm_dist + f.dims.nose_length) }));

    Material solid;
    solid.lit = true;   // lit = the backend applies aerodynamic heating
    b.DrawModel(hull_, hullM, solid);
    for (const FinPose& fin : f.fins) b.DrawModel(fins_[fin.section], fin.model, solid);
    if (f.heating > 0.25f) drawWake(b, f);
    if (!f.has_engine) return;   // engineless stage (e.g. nosecone): no bell, thrust line or plume
    b.DrawModel(bell_, f.bell, solid);

    if (f.debris) return;

    drawThrustAxis(b, f);
    if (f.firing) drawPlume(b, f);
}

void RocketModel::drawThrustAxis(RenderBackend& b, const RocketFrame& f) const {
    // The thrust line out of the gimbal pivot, beside a dashed reference along
    // the body axis: the angle between them is the nozzle deflection, readable
    // even at a degree or two where the bell itself barely moves.
    const RVec3  pivot = { f.bell.m[12], f.bell.m[13], f.bell.m[14] };
    const RVec3  aft   = unit({ -f.hull.m[8], -f.hull.m[9], -f.hull.m[10] });
    const double len   = dims_.length * 0.6 + dims_.bell_length;   // metres, past the bell exit

    std::vector<LineVertex> v;
    const int dashes = 10;
    const RColor ref = theme::withAlpha(theme::kInactive, 200);
    for (int i = 0; i < dashes; ++i) {
        v.push_back({ along(pivot, aft, len * i / dashes), ref });
        v.push_back({ along(pivot, aft, len * (i + 0.5) / dashes), ref });
    }
    const RColor thr = f.firing ? theme::kActive : theme::withAlpha(theme::kActive, 140);
    RVec3 tip = along(pivot, f.exhaust_dir, len);
    v.push_back({ pivot, thr });
    v.push_back({ tip, thr });
    // A short crossbar at the end marks it as the thrust line.
    RVec3 side = unit(rmath::cross(f.exhaust_dir, aft));
    if (rmath::length(side) < 0.5f) side = unit(rmath::cross(f.exhaust_dir, { 0, 1, 0 }));
    v.push_back({ along(tip, side, -dims_.radius * 0.6), thr });
    v.push_back({ along(tip, side,  dims_.radius * 0.6), thr });
    b.DrawLines(v.data(), v.size(), 1.0f);
}

void RocketModel::drawPlume(RenderBackend& b, const RocketFrame& f) const {
    // Streamlines leaving the bell. In thick air the jet is squeezed into a flame
    // that closes to a point; as the air thins it balloons out into a wide fan.
    const float vac  = 1.0f - f.air;
    const float exitR = (float)((dims_.sections.empty() ? dims_.radius : dims_.sections.front().radius) * 1.1);
    const float len  = (float)fmax(dims_.length, exitR * 8.0) * (0.9f + 1.1f * vac) * (0.35f + 0.65f * f.thrust) * (0.94f + 0.06f * f.flick);
    RVec3 e1, e2;
    basis(f.exhaust_dir, e1, e2);

    auto radiusAt = [&](float s) {
        return exitR * (1.0f + (0.25f + 5.0f * vac * vac) * powf(s, 0.7f)) * powf(1.0f - s, 0.75f * f.air);
    };
    auto point = [&](float s, float r, float a) {
        RVec3 p = along(f.nozzle, f.exhaust_dir, len * s);
        return along(along(p, e1, r * cosf(a)), e2, r * sinf(a));
    };
    const RColor hot = { 255, 244, 214, 255 }, flame = { 255, 160, 60, 255 }, tail = { 190, 60, 20, 255 };
    auto colour = [&](float s) { return s < 0.35f ? mix(hot, flame, s / 0.35f) : mix(flame, tail, (s - 0.35f) / 0.65f); };

    std::vector<LineVertex> v;
    const float t = f.time;
    // Two shells of streamlines; brightness runs down each one in waves.
    auto shell = [&](int lines, float scale, float reach, float bright, int salt) {
        const int seg = 14;
        for (int i = 0; i < lines; ++i) {
            const float a = (float)consts::TAU * (i + 0.5f * salt) / lines;
            const float phase = hash(i, salt), speed = 2.2f + 0.8f * hash(i, salt + 7);
            const float end = reach * (0.8f + 0.2f * sinf(t * 23.0f + phase * 40.0f));
            LineVertex prev{};
            for (int k = 0; k <= seg; ++k) {
                const float s = end * k / seg;
                const float wave = 0.6f + 0.4f * sinf((float)consts::TAU * (s * 3.0f - t * speed + phase));
                const float alpha = bright * wave * f.thrust * powf(1.0f - s / (end * 1.001f), 0.8f);
                const LineVertex cur = { point(s, radiusAt(s) * scale, a), faded(colour(s), alpha) };
                if (k) { v.push_back(prev); v.push_back(cur); }
                prev = cur;
            }
        }
    };
    shell(20, 1.0f, 1.0f, 0.85f, 1);
    shell(10, 0.45f, 0.65f, 1.0f, 2);

    // Rings carried down the jet give it speed.
    for (int k = 0; k < 6; ++k) {
        const float s = (k + t * 3.0f - floorf(t * 3.0f)) / 6.0f, r = radiusAt(s);
        const RColor c = faded(colour(s), 0.55f * f.thrust * (1.0f - s));
        const int n = 20;
        for (int i = 0; i < n; ++i) {
            v.push_back({ point(s, r, (float)consts::TAU * i / n), c });
            v.push_back({ point(s, r, (float)consts::TAU * (i + 1) / n), c });
        }
    }
    b.DrawLines(v.data(), v.size(), 1.5f);

    // Mach diamonds: shocks that need air to push back, so they fade with altitude.
    if (f.air <= 0.12f) return;
    const float spacing = exitR * (1.5f + 1.2f * vac);
    for (int k = 1; k <= 5; ++k) {
        const float dist = spacing * k, fade = 1.0f - (k - 1) / 5.0f;
        if (dist > len * 0.7f) break;
        const float sz = (float)(exitR * 0.4 * consts::M_TO_KM) * (0.6f + 0.4f * fade);
        b.DrawModel(diamond_, rmath::placeSphere(along(f.nozzle, f.exhaust_dir, dist), sz),
                    glow({ 215, 230, 255, 255 }, f.air * f.thrust * fade));
    }
}

void RocketModel::drawWake(RenderBackend& b, const RocketFrame& f) const {
    // Hot streaks peeling off the hull and trailing back along the airflow.
    const float strength = (f.heating - 0.25f) / 0.75f;
    RVec3 e1, e2;
    basis(f.vel_dir, e1, e2);
    const RVec3 nose = unit({ f.hull.m[8], f.hull.m[9], f.hull.m[10] });
    const float L = (float)(dims_.length + dims_.nose_length), top = (float)(dims_.cm_dist + dims_.nose_length);
    std::vector<LineVertex> v;
    for (int i = 0; i < 28; ++i) {
        const float cycle = f.time * (3.0f + 2.0f * hash(i, 3)) + hash(i, 4);
        const int   salt  = 10 + (int)floorf(cycle) % 64;
        const float age   = cycle - floorf(cycle);
        const float a = (float)consts::TAU * hash(i, salt), r = (float)dims_.radius * (1.05f + 0.4f * hash(i, salt + 1));
        RVec3 p = along(f.center, nose, top - L * hash(i, salt + 2));
        p = along(along(p, e1, r * cosf(a)), e2, r * sinf(a));
        const float back = L * 1.5f * age, size = L * (0.1f + 0.35f * strength);
        const float alpha = strength * (1.0f - age);
        v.push_back({ along(p, f.vel_dir, -back), faded({ 255, 225, 170, 255 }, alpha) });
        v.push_back({ along(p, f.vel_dir, -back - size), faded({ 255, 90, 20, 255 }, 0.0f) });
    }
    b.DrawLines(v.data(), v.size(), 1.5f);
}

void RocketModel::drawDetonation(RenderBackend& b, const RocketFrame& f) const {
    const float a      = f.det_time;    // seconds since detonation
    const float Dfire  = 1.5f;          // fireball lifetime
    const float Dtotal = 4.0f;          // incl. lingering smoke
    if (a > Dtotal) return;             // fully dissipated: the rocket is gone

    // Concentric wire shells about the rocket's position, a few tens of metres
    // across (floored so small rockets still read), same timeline as bgfx.
    const float Rmax = (float)(fmax(dims_.radius * 25.0, 30.0) * consts::M_TO_KM);   // km
    auto shell = [&](float radiusKm, RColor c, float alpha) {
        if (alpha <= 0.002f || radiusKm <= 0.0f) return;
        b.DrawModel(shell_, rmath::placeSphere(f.center, radiusKm), glow(c, alpha));
    };

    // Flash: a brief bright burst at t=0.
    if (a < 0.12f) {
        float p = a / 0.12f;
        shell(Rmax * (0.5f + 0.6f * p), { 255, 250, 235, 255 }, 1.0f - p);
    }

    // Fireball: nested layers, ease-out expansion, fading over Dfire.
    if (a < Dfire) {
        float p    = a / Dfire;
        float R    = Rmax * (1.0f - (1.0f - p) * (1.0f - p));   // fast then slowing
        float env  = 1.0f - p;
        float turb = 0.9f + 0.15f * f.flick;
        shell(R * 1.15f * turb, { 200,  70,  20, 255 }, env * 0.55f);   // smoky outer
        shell(R * 0.85f * turb, { 255, 130,  40, 255 }, env * 0.85f);   // flame body
        shell(R * 0.50f,        { 255, 230, 180, 255 }, 1.0f - p * p);  // hot core
    }

    // Shockwave: a fast thin front, gone by 0.6 s.
    if (a < 0.6f) {
        float p = a / 0.6f;
        shell(Rmax * (0.4f + 1.8f * p), { 200, 220, 255, 255 }, (1.0f - p) * 0.5f);
    }

    // Fragments: thrown out in all directions, slowed by the air, falling as they cool.
    std::vector<LineVertex> v;
    const int n = 110;
    for (int i = 0; i < n; ++i) {
        const float z = 1.0f - 2.0f * (i + 0.5f) / n, r = sqrtf(1.0f - z * z), th = 2.399963f * i;
        const RVec3 dir = { r * cosf(th), z, r * sinf(th) };
        const float reach = Rmax * 1000.0f * (1.2f + 2.6f * hash(i, 1)), life = 1.5f + 2.5f * hash(i, 2);
        if (a > life) continue;
        auto at = [&](float t) {
            t = fmaxf(t, 0.0f);
            return along(along(f.center, dir, reach * (1.0f - expf(-1.6f * t))), f.up, -4.9f * t * t);
        };
        const float q = a / life;
        v.push_back({ at(a), faded(mix({ 255, 240, 200, 255 }, { 255, 90, 20, 255 }, q), 1.0f - q) });
        v.push_back({ at(a - 0.12f), faded({ 255, 90, 20, 255 }, 0.0f) });
    }
    b.DrawLines(v.data(), v.size(), 1.5f);

    // Lingering smoke: a dim shell that slowly grows and fades out by Dtotal.
    const float s0 = Dfire * 0.6f;
    if (a > s0) {
        float q = clamp01((a - s0) / (Dtotal - s0));
        shell(Rmax * (1.0f + 0.6f * q), { 120, 80, 60, 255 }, (1.0f - q) * 0.45f);
    }
}

}
