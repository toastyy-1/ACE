#include "explosions.hpp"
#include "geometry.hpp"
#include "rocket_frame.hpp"
#include "../sim/inc/ins.hpp"
#include <algorithm>
#include <cmath>
#include <functional>

namespace renderer {

namespace {

constexpr size_t kMaxBlasts = 40;
constexpr int    kFacets    = 16;      // around the hull, as in the rocket model
constexpr double kStep      = 0.02;    // s
constexpr double kJoulesPerKg = 1.0e7; // impact energy that counts as a kg of propellant
constexpr float  kSmokeLife = 9.0f;    // s, trails behind the pieces

const Vec3 kOmega = { 0, 0, 1 };

float smoothstep(float lo, float hi, float x) {
    const float t = std::clamp((x - lo) / (hi - lo), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

RColor faded(RColor c, float alpha) {
    c.a = (unsigned char)(std::clamp(alpha, 0.0f, 1.0f) * 255.0f);
    return c;
}

// Slows a body by quadratic drag: it loses its speed over a distance of about L.
void drag(Vec3& v, double L, double dt) { v /= 1.0 + v.mag() * dt / L; }

// How far a burst has swelled by age t, as a multiple of its sea level size. Thin
// air holds it back less, and in vacuum it never stops.
double swell(double t, double te, double air) {
    const double T = te * std::pow(std::max(air, 1e-9), -1.0 / 3.0);
    return T / te * (1.0 - std::exp(-t / T));
}

// How long ago two rockets were closest (s, 0 or less). At orbital speeds the snapshot
// that first shows a collision is already hundreds of metres past it.
double closest(const RocketSnapshot& a, const RocketSnapshot& b) {
    const Vec3 dr = b.r - a.r, dv = airVelocity(b) - airVelocity(a);
    const double dv2 = dv.dot(dv);
    return dv2 > 0 ? std::clamp(-dr.dot(dv) / dv2, -0.3, 0.0) : 0.0;
}

void square(const RVec3& d, RVec3& e1, RVec3& e2) {
    e1 = rmath::normalize(rmath::cross(d, std::fabs(d.y) < 0.9f ? RVec3{ 0, 1, 0 } : RVec3{ 1, 0, 0 }));
    e2 = rmath::cross(d, e1);
}

// Glowing gas or metal: 0 is cold smoke, 1 is white hot.
RColor fireColor(float heat) {
    static const struct { float at; float r, g, b; } ramp[] = {
        { 0.00f,  70,  68,  70 }, { 0.15f, 110,  34,  18 }, { 0.35f, 215,  62,  14 },
        { 0.60f, 255, 140,  34 }, { 0.80f, 255, 214, 110 }, { 1.00f, 255, 248, 228 },
    };
    heat = std::clamp(heat, 0.0f, 1.0f);
    int i = 0;
    while (i < 4 && heat > ramp[i + 1].at) ++i;
    const auto &a = ramp[i], &b = ramp[i + 1];
    const float u = (heat - a.at) / (b.at - a.at);
    return { (unsigned char)(a.r + (b.r - a.r) * u), (unsigned char)(a.g + (b.g - a.g) * u),
             (unsigned char)(a.b + (b.b - a.b) * u), 255 };
}

// A scorched hull edge that glows while it is hot.
RColor metal(float heat, float alpha) {
    const RColor hot = fireColor(heat);
    const float u = smoothstep(0.02f, 0.3f, heat);
    auto mix = [u](unsigned char h) { return (unsigned char)(205.0f + (h - 205.0f) * u); };
    return faded({ mix(hot.r), mix(hot.g), mix(hot.b), 255 }, alpha);
}

} // namespace

Vec3 Explosions::rndDir() {
    const double z = rnd(-1, 1), a = rnd(0, consts::TAU), r = std::sqrt(1 - z * z);
    return { r * std::cos(a), r * std::sin(a), z };
}

// --- setting one off -----------------------------------------------------------

void Explosions::Update(std::vector<RocketSnapshot>& rockets, int selected, double dt) {
    // New ones first. A collision flags both rockets in the same step, so the other
    // one is whichever also just blew up and passes closest.
    std::vector<const RocketSnapshot*> fresh;
    for (const RocketSnapshot& s : rockets)
        if (s.exploded && std::find(seen_.begin(), seen_.end(), s.id) == seen_.end()) fresh.push_back(&s);
    for (const RocketSnapshot* s : fresh) {
        const RocketSnapshot* other = nullptr;
        double best = 1e18;
        for (const RocketSnapshot* o : fresh) {
            if (o == s || !s->collided || !o->collided) continue;
            const double d = (o->r - s->r + (airVelocity(*o) - airVelocity(*s)) * closest(*s, *o)).mag();
            if (d < best) { best = d; other = o; }
        }
        if (blasts_.size() >= kMaxBlasts)   // make room, but never at the cost of the one being watched
            blasts_.erase(blasts_.begin() + (blasts_.front().rocket.id == selected ? 1 : 0));
        ignite(*s, other);
        seen_.push_back(s->id);
    }

    if (!rockets.empty()) {
        const double moved = rockets.front().t - sim_t_;
        if (moved > 0.0) dt = std::min(dt, moved);
        sim_t_ = rockets.front().t;
    }
    for (Blast& b : blasts_) {
        const int n = std::max(1, (int)std::ceil(dt / kStep));
        for (int i = 0; i < n; ++i) advance(b, dt / n);
    }
    std::erase_if(blasts_, [](const Blast& b) { return b.t > b.life; });

    for (Blast& b : blasts_) {
        auto it = std::find_if(rockets.begin(), rockets.end(), [&](const RocketSnapshot& r) { return r.id == b.rocket.id; });
        if (it == rockets.end()) it = rockets.insert(rockets.end(), b.rocket);
        it->r = b.core.r;
        it->v = b.core.v + surface_velocity_eci(b.core.r);
        it->a = it->a_thrust = it->a_drag = {};
        b.rocket = *it;
    }
}

void Explosions::ignite(const RocketSnapshot& s, const RocketSnapshot* other) {
    Blast& b = blasts_.emplace_back();
    b.rocket = s;
    const Vec3 v = airVelocity(s);
    double fire  = s.propellant;
    Vec3   r = s.r, v_cm = v, contact = s.r;
    double k = 0;   // share of the way each rocket is knocked toward their common velocity

    if (other) {
        const Vec3   dr = other->r - s.r, dv = airVelocity(*other) - v;
        const double dv2 = dv.dot(dv), M = s.mass + other->mass, back = closest(s, *other);
        r       = s.r + v * back;
        contact = r + (dr + dv * back) * 0.5;
        b.dv    = std::sqrt(dv2);
        b.axis  = b.dv > 1.0 ? dv / b.dv : Vec3{};
        v_cm    = v + dv * (other->mass / std::max(M, 1.0));
        k       = 1.0 / (1.0 + b.dv / 500.0);
        fire   += 0.25 * s.mass * other->mass / std::max(M, 1.0) * dv2 / kJoulesPerKg;   // half the energy each
    }

    // Size and duration of real propellant fireballs, from their mass in kg (CCPS).
    fire     = std::max(fire, 20.0 + 0.05 * s.mass);
    b.R      = std::min(2.9 * std::cbrt(fire), 400.0);
    b.t_fire = fire < 30000 ? 0.45 * std::cbrt(fire) : 2.6 * std::pow(fire, 1.0 / 6.0);
    b.te     = 0.22 * std::sqrt(b.R / 18.0);
    b.life   = std::clamp(16.0 + 2.0 * b.t_fire, 20.0, 45.0);
    b.air    = std::exp(-std::max(altitudeOf(r), 0.0) / 8000.0);
    b.at     = r;
    b.core   = { r, v + (v_cm - v) * k };

    breakUp(b, v_cm, k, contact);
    burst(b, { r, v }, v_cm, k, b.R, 46, 260);

    if (s.propellant > 1.0 && !b.pieces.empty())
        for (int i = 0; i < 4; ++i)
            b.pops.push_back({ rnd(0.25, 1.0) * (0.6 + 0.35 * b.t_fire), (int)rnd(0, (double)b.pieces.size() - 0.01) });
}

void Explosions::breakUp(Blast& b, const Vec3& v_cm, double k, const Vec3& contact) {
    const RocketSnapshot& s = b.rocket;
    if (s.stack.empty()) return;
    const Vec3   v = airVelocity(s), hit = rotate_by_quat(s.q_rocket.conjugate(), contact - s.r);
    const double L = std::max(s.length + s.nose_length, 1.0);
    const double push = 2.2 * b.R, scatter = std::min(0.1 * b.dv, 350.0);   // m/s

    // `c` is the piece's place on the rocket, body frame.
    auto add = [&](int shape, const Vec3& c, const Quat& q, double size, double beta) {
        const Vec3   out  = Vec3{ c.x, c.y, 0 }.mag() > 1e-6 ? Vec3{ c.x, c.y, 0 }.unit() : Vec3{};
        const double near = b.dv > 0 ? std::exp(-std::pow((c - hit).mag() / (0.3 * L), 2)) : 0.0;
        const double share = std::clamp((k + (1 - k) * 0.6 * near) * rnd(0.6, 1.2), 0.0, 1.0);
        const double light = std::pow(60.0 / beta, 0.4);   // light pieces are thrown harder
        const Vec3   kick  = rotate_by_quat(s.q_rocket, out * rnd(0.4, 1.0) + Vec3{ 0, 0, c.z / L * 0.8 }) + rndDir() * 0.4;
        Piece p;
        p.b.r   = b.at + rotate_by_quat(s.q_rocket, c);
        p.b.v   = v + (v_cm - v) * share + rotate_by_quat(s.q_rocket, s.w.cross(c))
                + kick * (push * light * (0.04 + 0.96 * std::pow(rnd(0, 1), 1.8))) + rndDir() * (scatter * (0.3 + near) * std::pow(rnd(0, 1), 2.5));
        p.q     = s.q_rocket * q;
        p.w     = s.w + rndDir() * (rnd(2.0, 9.0) * light);
        p.shape = shape;
        p.beta  = beta;
        p.size  = (float)size;
        p.heat  = (float)rnd(0.7, 1.0);
        p.cool  = (float)rnd(0.8, 2.6);
        p.smokes    = false;
        p.last_puff = p.b.r;
        b.pieces.push_back(p);
    };
    auto shape = [&](Mesh m) { b.shapes.push_back(std::move(m)); return (int)b.shapes.size() - 1; };

    // A torn sheet of hull between two heights and two facets. The tears are the same
    // on both sides of a break, so the pieces fit together at the start.
    using Profile = std::function<double(double)>;   // hull radius at height u in [0,1]
    auto tear = [&](int row, int facet) { return 0.3 * std::sin(row * 12.9 + (facet % kFacets) * 78.2 + s.id * 3.1); };
    auto panel = [&](const Profile& radius, double z0, double len, int row, int rows, int f0, int f1, double beta) {
        auto point = [&](int f, int side) {
            const int    i = row + side;
            const double u = i == 0 ? 0.0 : i == rows ? 1.0 : (i + tear(i, f)) / rows;
            const double a = consts::TAU * f / kFacets, r = radius(u);
            return Vec3{ r * std::cos(a), r * std::sin(a), z0 + len * u };
        };
        Vec3 c{};
        for (int f = f0; f <= f1; ++f) c += (point(f, 0) + point(f, 1)) / (2.0 * (f1 - f0 + 1));
        Mesh   m;
        double size = 0;
        for (int f = f0; f <= f1; ++f)
            for (int side = 0; side < 2; ++side) {
                const Vec3   p = point(f, side), q = p - c;
                const double a = consts::TAU * f / kFacets;
                m.verts.push_back({ toF(q), { (float)std::cos(a), (float)std::sin(a), 0 }, 0, 0, kWhite });
                size = std::max(size, q.mag());
            }
        for (uint32_t i = 0; i + 1 < (uint32_t)(f1 - f0 + 1); ++i) {
            const uint32_t n = 2 * i;
            for (uint32_t j : { n, n + 2, n + 3, n, n + 3, n + 1 }) m.idx.push_back(j);
        }
        add(shape(std::move(m)), c, { 1, 0, 0, 0 }, size, beta);
    };

    double z = s.cm_dist - s.length;   // aft end of the stage
    for (const StageShape& st : s.stack) {
        const double  R = st.geometry.radius;
        const Shape   kind = st.geometry.shape;
        const Profile radius = [=](double u) {
            return kind == Shape::Cone ? R * (1 - u) : kind == Shape::Sphere ? R * 2 * std::sqrt(std::max(u * (1 - u), 0.0)) : R;
        };
        const int rows = std::clamp((int)std::lround(st.length / (3.0 * R)), 2, 5);
        for (int row = 0; row < rows; ++row) {
            if (rnd(0, 1) < 0.3) { panel(radius, z, st.length, row, rows, 0, kFacets, rnd(90, 200)); continue; }   // a whole ring
            for (int f = (int)rnd(0, 4), end = f + kFacets; f < end;) {
                const int next = std::min(end, f + (int)rnd(3, 6.99));
                panel(radius, z, st.length, row, rows, f, next, rnd(18, 70));
                f = next;
            }
        }

        const FinSet& fins = st.fins;
        if (fins.N > 0 && fins.s > 0) {
            const int fin = shape(geom::buildFin({ fins.c_r, fins.c_t, fins.s, fins.x_t, fins.t }, kWhite));
            for (int i = 0; i < fins.N; ++i) {
                const double phi = consts::TAU * i / fins.N;
                add(fin, { R * std::cos(phi), R * std::sin(phi), z + st.length - fins.x_f - 0.5 * fins.c_r },
                    { std::cos(phi / 2), 0, 0, std::sin(phi / 2) }, std::max(fins.c_r, fins.s), rnd(40, 90));
            }
        }
        z += st.length;
    }

    if (s.nose_length > 0) {
        Mesh m;
        const float h = (float)s.nose_length / 2;
        geom::appendFrustum(m, -h, h, (float)s.stack.back().geometry.radius, 0.0f, kFacets, kWhite, false, false);
        add(shape(std::move(m)), { 0, 0, s.cm_dist + h }, { 1, 0, 0, 0 }, h, 260);
    }
    if (s.has_engine) {
        const double R = s.stack.front().geometry.radius, h = bellLength(s) / 2;
        std::vector<RVec3> profile;
        for (int i = 4; i >= 0; --i) {
            const double u = i / 4.0;
            profile.push_back({ (float)(h - 2 * h * u), (float)(R * (0.4 + 0.75 * std::pow(u, 1.5))), 0 });
        }
        Mesh m;
        geom::appendRevolve(m, profile, kFacets, kWhite, false);
        add(shape(std::move(m)), { 0, 0, s.cm_dist - s.engine_dist - h }, { 1, 0, 0, 0 }, h, 320);
    }

    // Scraps from the inside: a few jagged shapes, each used many times.
    for (int i = 0; i < 5; ++i) {
        const float d = (float)(s.radius * rnd(0.2, 0.5));
        Mesh m;
        geom::appendTriangle(m, { -d, -0.5f * d, 0 }, { d, -0.3f * d, 0.2f * d }, { 0.2f * d, d, 0 }, kWhite);
        if (i % 2) geom::appendTriangle(m, { d, -0.3f * d, 0.2f * d }, { 1.4f * d, 0.8f * d, -0.3f * d }, { 0.2f * d, d, 0 }, kWhite);
        const int scrap = shape(std::move(m));
        for (int j = 0; j < 8; ++j)
            add(scrap, { rnd(-0.6, 0.6) * s.radius, rnd(-0.6, 0.6) * s.radius, s.cm_dist - s.length * rnd(0, 1) },
                { 1, 0, 0, 0 }, 1.4 * d, rnd(8, 40));
    }
    b.first_shape = next_shape_;
    next_shape_  += (unsigned)b.shapes.size();

    // The heaviest pieces burn as they fly.
    std::vector<Piece*> heavy;
    for (Piece& p : b.pieces) heavy.push_back(&p);
    std::sort(heavy.begin(), heavy.end(), [](const Piece* x, const Piece* y) { return x->beta > y->beta; });
    for (size_t i = 0; i < heavy.size() && i < 8; ++i) heavy[i]->smokes = true;
}

void Explosions::burst(Blast& b, const Body& at, const Vec3& v_cm, double k, double R, int clouds, int sparks) {
    const double air = std::max(b.air, 1e-9), scatter = std::min(0.12 * b.dv, 400.0);
    for (int i = 0; i < clouds; ++i) {
        Cloud c;
        if (i % 4 == 0) {
            // Each clump keeps a different share of the old speed and is stopped by the
            // air over a different distance, which draws a fast burst out along its path.
            const double u = rnd(0, 1);
            c.b      = { at.r, at.v + (v_cm - at.v) * std::clamp(k * rnd(0.4, 1.6), 0.0, 1.0) };
            c.L      = R * (0.7 + 1.9 * u * u) / air;
            c.spread = (float)std::cbrt(rnd(0.02, 1.0)) * 0.72f;
            c.dir    = rndDir();
        } else {
            c      = b.clouds[b.clouds.size() - i % 4];
            c.dir += rndDir() * (0.42 / c.spread);
            c.L   *= rnd(0.9, 1.1);
        }
        c.born   = b.t;
        c.R      = (float)R;
        c.size   = (float)(0.15 + 0.29 * std::pow(rnd(0, 1), 1.4));
        c.cool   = (float)rnd(0.55, 1.35);
        c.seed   = (float)rnd(0, 200);
        b.clouds.push_back(c);
    }
    for (int i = 0; i < sparks; ++i) {
        const double fast = std::exp(std::normal_distribution<double>(0.0, 0.55)(rng_));
        Spark p;
        p.b    = { at.r, at.v + (v_cm - at.v) * std::clamp(k * rnd(0.2, 2.0), 0.0, 1.0)
                         + rndDir() * (3.2 * R * fast) + rndDir() * (scatter * rnd(0.0, 1.0)) };
        p.beta = rnd(12, 110);
        p.born = b.t;
        p.life = (float)(rnd(0.6, 2.2) * (0.6 + 0.3 * b.t_fire));
        b.sparks.push_back(p);
    }
    b.flashes.push_back({ { at.r, at.v + (v_cm - at.v) * k }, b.t, (float)R });
}

// --- flying --------------------------------------------------------------------

void Explosions::advance(Blast& b, double dt) {
    b.t += dt;
    const double w   = planet::EARTH.rotation_rate;
    const Vec3   up  = b.core.r.unit();
    const Vec3   g   = INS::gravity_eci(b.core.r) - kOmega.cross(b.core.v) * (2 * w) - kOmega.cross(kOmega.cross(b.core.r)) * (w * w);
    const double rho = 1.225 * std::max(b.air, 1e-12);
    const double floats = std::min(1.0, b.air * 20.0);   // how far the air carries the gas instead of letting it fall

    auto land = [&](Body& o, double height) {   // true if it touched the ground
        const double d = altitudeOf(o.r) - height;
        if (d >= 0) return false;
        const Vec3 n = o.r.unit();
        o.r -= n * d;
        const double vn = o.v.dot(n);
        if (vn < 0) o.v = (o.v - n * vn) * 0.6 - n * (vn * 0.25);
        return true;
    };

    drag(b.core.v, 1.4 * b.R / std::max(b.air, 1e-9), dt);
    b.core.v += (g * (1 - floats) + up * (floats * 3.0 * std::exp(-b.t / b.t_fire))) * dt;
    b.core.r += b.core.v * dt;
    land(b.core, 0.4 * b.R);

    for (Piece& p : b.pieces) {
        p.b.v += g * dt;
        drag(p.b.v, 2 * p.beta / rho, dt);
        p.b.r += p.b.v * dt;
        if (land(p.b, 0.3 * p.size)) {
            p.w *= 0.5;
            if (p.b.v.mag() < 1.0) p.b.v = p.w = {};
        }
        p.q = (p.q + p.q * Quat{ 0, p.w.x, p.w.y, p.w.z } * (0.5 * dt)).normalize();

        const double gap = 0.05 * b.R / std::cbrt(b.air);
        const Vec3   d   = p.b.r - p.last_puff;
        if (p.smokes && b.air > 0.02 && b.t < 0.8 * b.t_fire + 2.0 && d.mag() > gap) {
            const int n = std::min((int)(d.mag() / gap), 20);
            for (int i = 1; i <= n; ++i) b.smoke.push_back({ p.last_puff + d * ((double)i / n), d.unit(), b.t, (float)rnd(0, 6.28) });
            p.last_puff = p.b.r;
        }
    }

    for (Spark& p : b.sparks) {
        p.b.v += g * dt;
        drag(p.b.v, 2 * p.beta / rho, dt);
        p.b.r += p.b.v * dt;
        land(p.b, 0.0);
    }

    double reach = 0;
    for (Cloud& c : b.clouds) {
        const double age = b.t - c.born, grown = swell(age, b.te, b.air);
        const Vec3   off = c.dir * (c.R * c.spread * grown);
        // Hot gas rises, fastest in the middle, which rolls the top into a mushroom.
        const double aside = (off - up * off.dot(up)).mag() / std::max(c.R * grown, 1.0);
        const double lift  = 16.0 * std::exp(-1.2 * age / (b.t_fire * c.cool)) * (1.25 - aside);
        c.b.v += (g * (1 - floats) + up * (floats * lift)) * dt;
        drag(c.b.v, c.L, dt);
        c.b.r += c.b.v * dt;
        reach += ((c.b.r - b.core.r).mag() + c.R * std::min(grown, 3.0)) / b.clouds.size();
    }
    if (b.t < std::max(1.5, 0.8 * b.t_fire)) b.reach = std::max(b.reach, std::min(1.5 * reach, 5.0 * b.R));
    else b.reach = 0;   // it has had its moment, zoom in as you like

    for (Pop& p : b.pops) {
        if (b.t < p.t) continue;
        const Body at = b.pieces[p.piece].b;
        burst(b, at, at.v, 0, b.R * rnd(0.22, 0.42), 6, 40);
        p.t = 1e9;
    }

    std::erase_if(b.sparks, [&](const Spark& p) { return b.t - p.born > p.life; });
    std::erase_if(b.smoke, [&](const Smoke& p) { return b.t - p.born > kSmokeLife; });
    std::erase_if(b.flashes, [&](const Flash& f) { return b.t - f.born > 0.45; });
}

double Explosions::Reach(int id) const {
    for (const Blast& b : blasts_) if (b.rocket.id == id) return b.reach;
    return 0;
}

void Explosions::Shake(RCamera& cam, const ViewSpace& view) const {
    const float dist = rmath::length(rmath::sub(cam.target, cam.position));
    for (const Blast& b : blasts_) {
        const float d     = rmath::length(rmath::sub(view.at(b.at), cam.position)) * (float)consts::KM_TO_M;
        const float since = (shockRadius(b) - d) / 340.0f;   // s since it got here
        if (since < 0.0f || since > 1.2f) continue;
        const float amp = 0.035f * (float)std::sqrt(b.air) * std::min(1.0f, 4.0f * (float)b.R / std::max(d, 1.0f))
                        * std::exp(-since * 4.5f) * dist, t = since * 40.0f;
        const RVec3 fwd = rmath::normalize(rmath::sub(cam.target, cam.position));
        const RVec3 side = rmath::normalize(rmath::cross(fwd, cam.up));
        cam.target = rmath::add(cam.target, side, amp * std::sin(t));
        cam.target = rmath::add(cam.target, cam.up, amp * std::sin(t * 1.37f + 1.0f));
    }
}

// --- drawing -------------------------------------------------------------------

void Explosions::ring(const RVec3& c, const RVec3& e1, const RVec3& e2, float r, RColor col, float rough, float seed) {
    const int n = rough > 0.0f ? 9 : 72;
    RVec3 prev{};
    for (int i = 0; i <= n; ++i) {
        const float a = (float)consts::TAU * (i % n) / n;
        const float q = r * (1.0f + rough * std::sin(3 * a + seed));
        const RVec3 cur = rmath::add(rmath::add(c, e1, q * std::cos(a)), e2, q * std::sin(a));
        if (i) { frame_.lines.push_back({ prev, col }); frame_.lines.push_back({ cur, col }); }
        prev = cur;
    }
}

void Explosions::drawLines(const Scene& s, const Blast& b) {
    const float km = (float)consts::M_TO_KM;
    std::vector<LineVertex>& out = frame_.lines;
    const RVec3 at = s.view.at(b.at), core = s.view.at(b.core.r), up = ViewSpace::dir(b.at);
    const float R = (float)b.R * km, t = (float)b.t, air = (float)b.air;
    RVec3 e1, e2;

    // Sparks are streaks along their motion as seen from the wreck.
    for (const Spark& p : b.sparks) {
        const float q = (float)((b.t - p.born) / p.life);
        const RColor c = fireColor(1.0f - 0.8f * q);
        const RVec3 head = s.view.at(p.b.r);
        out.push_back({ head, faded(c, 1.4f * (1.0f - q)) });
        out.push_back({ s.view.at(p.b.r - (p.b.v - b.core.v) * std::min(0.07, b.t - p.born)), faded(c, 0.0f) });
    }

    // Smoke behind the burning pieces, in the same uneven rings as the exhaust.
    for (const Smoke& p : b.smoke) {
        const float age = (float)(b.t - p.born), q = age / kSmokeLife;
        const float alpha = 0.6f * (1.0f - q) * (1.0f - q) * std::min(1.0f, 4.0f * (float)std::sqrt(b.air));
        square(ViewSpace::dir(p.axis), e1, e2);
        ring(s.view.at(p.r), e1, e2, R * (0.02f + 0.09f * std::sqrt(q)) / std::cbrt(air), faded(fireColor(0.75f * std::exp(-age * 2.2f)), alpha),
             0.12f + 0.25f * q, p.seed);
    }

    // Flash: a burst of rays, never smaller than a bright star so a far one still shows.
    for (const Flash& f : b.flashes) {
        const float age = (float)(b.t - f.born), level = std::exp(-age / 0.09f);
        const RVec3 c = s.view.at(f.b.r + f.b.v * age);
        const float len = std::max(f.R * km * 1.9f, s.Range(c) * 0.03f) * (0.5f + 2.0f * age);
        for (int i = 0; i < 44; ++i) {
            const float z = 1.0f - 2.0f * (i + 0.5f) / 44, r = std::sqrt(1.0f - z * z), a = 2.399963f * i;
            const RVec3 d = { r * std::cos(a), z, r * std::sin(a) };
            const float l = len * (0.45f + 0.55f * std::fabs(std::sin(i * 12.9f + f.R)));
            out.push_back({ c, faded({ 255, 250, 235, 255 }, level * 1.3f) });
            out.push_back({ rmath::add(c, d, l), faded({ 255, 190, 90, 255 }, 0.0f) });
        }
    }

    // Shock wave: a sphere of squeezed air, seen only at its rim, and as a circle
    // running out along the ground where it touches.
    const float Rs = shockRadius(b) * km, thin = 2.4f * R / Rs;
    const float shock = std::min(1.0f, thin * thin) * std::sqrt(air);
    if (shock > 0.02f) {
        const RVec3 eye = rmath::sub(s.cam.position, at);
        const float d = rmath::length(eye);
        if (Rs < 0.97f * d) {
            // The rim of a sphere sits a little toward the eye.
            const float along = Rs * Rs / d, r = Rs * std::sqrt(1.0f - Rs * Rs / (d * d));
            const RVec3 n = rmath::normalize(eye);
            square(n, e1, e2);
            for (float k : { 1.0f, 0.975f }) ring(rmath::add(at, n, along), e1, e2, r * k, faded({ 205, 225, 255, 255 }, shock * k * 0.8f), 0, 0);
        }
        const float h = (float)altitudeOf(b.at) * km;
        if (Rs > h) {
            square(up, e1, e2);
            const float r = std::sqrt(Rs * Rs - h * h);
            for (float k : { 1.0f, 0.95f }) ring(rmath::add(at, up, 0.0005f - h), e1, e2, r * k, faded({ 205, 225, 255, 255 }, shock * k), 0, 0);
        }
    }

    // In vacuum the gas leaves as a thin shell, and a hard hit throws a flat fan of
    // spray out square to the line the two rockets met along.
    const float vac = 1.0f - std::min(1.0f, 8.0f * air);
    if (vac > 0.0f) {
        const float grown = R * (0.3f + t / (float)b.te), fade = vac * std::min(1.0f, std::pow(3.0f * R / grown, 1.5f));
        const RVec3 n = rmath::normalize(rmath::sub(s.cam.position, core));
        square(n, e1, e2);
        if (fade > 0.02f) for (float k : { 1.0f, 0.93f }) ring(core, e1, e2, grown * k, faded({ 255, 205, 150, 255 }, 0.5f * fade * k), 0, 0);
        if (b.dv > 300.0 && fade > 0.02f) {
            square(ViewSpace::dir(b.axis), e1, e2);
            for (int i = 0; i < 160; ++i) {
                const float a = (float)consts::TAU * (i + 0.6f * std::sin(i * 7.7f)) / 160, j = 0.5f + 0.5f * std::sin(i * 78.2f);
                const RVec3 d = rmath::add(rmath::scaled(e1, std::cos(a)), e2, std::sin(a));
                out.push_back({ rmath::add(core, d, grown * (1.5f + 0.7f * j)), faded({ 255, 240, 215, 255 }, fade) });
                out.push_back({ rmath::add(core, d, grown * (1.0f + 0.3f * j)), faded({ 255, 150, 60, 255 }, 0.0f) });
            }
        }
    }
}

void Explosions::Draw(const Scene& s) {
    frame_.pieces.clear();
    frame_.clouds.clear();
    frame_.lines.clear();
    for (const Blast& b : blasts_) {
        const float end = std::min(1.0f, (float)(b.life - b.t) / 3.0f);
        for (const Piece& p : b.pieces) {
            const RMat4 turn = rmath::mul(rmath::viewBasis((float)consts::M_TO_KM), rmath::fromQuat(p.q.w, p.q.x, p.q.y, p.q.z));
            const RVec3 c = s.view.at(p.b.r);
            frame_.pieces.push_back({ b.first_shape + p.shape, &b.shapes[p.shape], rmath::mul(rmath::translate(c), turn), c,
                                      p.size * (float)consts::M_TO_KM, metal(p.heat * std::exp(-(float)b.t / p.cool), end) });
        }
        for (const Cloud& c : b.clouds) {
            const float age = (float)(b.t - c.born), grown = (float)swell(age, b.te, b.air), q = age / (float)(b.t_fire * c.cool);
            const float radius = c.R * c.size * (0.2f + 0.8f * grown + 0.55f * std::sqrt(q) * std::min(1.0f, 4.0f * (float)b.air));
            Vec3 r = c.b.r + c.dir * (c.R * c.spread * grown);
            const double low = 0.45 * radius - altitudeOf(r);
            if (low > 0) r += r.unit() * low;
            // It thins as it swells past its usual size, around the camera (which would only
            // see fog from inside), and at the end.
            const RVec3 at = s.view.at(r);
            const float gap  = rmath::length(rmath::sub(at, s.cam.position)) / (radius * (float)consts::M_TO_KM);
            const float thin = std::min(1.0f, std::pow(2.0f / std::max(grown, 0.01f), 2.4f));
            const float alpha = thin * end * smoothstep(1.1f, 2.4f, gap) * (1.0f - smoothstep(0.35f, 1.0f, age / (float)b.life));
            if (alpha < 0.01f) continue;
            const float heat = 0.4f * std::exp(-age / 0.2f) + 0.86f * std::exp(-1.5f * q);
            frame_.clouds.push_back({ at, radius * (float)consts::M_TO_KM, heat, alpha, c.seed, age });
        }
        drawLines(s, b);
    }
    auto range = [&](const RVec3& p) { return rmath::length(rmath::sub(p, s.cam.position)); };
    std::sort(frame_.clouds.begin(), frame_.clouds.end(),
              [&](const ExplosionFrame::Cloud& x, const ExplosionFrame::Cloud& y) { return range(x.center) > range(y.center); });
    s.backend.DrawExplosions(frame_);
}

}
