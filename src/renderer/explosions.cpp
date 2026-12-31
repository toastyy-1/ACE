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
constexpr float  kMaxGas    = 3200;    // billows on screen, shared by every explosion
constexpr size_t kMaxLights = 8, kMaxWaves = 8, kMaxShells = 6;

const Vec3 kOmega = { 0, 0, 1 };

float smoothstep(float lo, float hi, float x) {
    const float t = std::clamp((x - lo) / (hi - lo), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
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
    b.at     = r + (contact - r) * 0.7;
    b.core   = { b.at, v + (v_cm - v) * k };
    if (other && b.dv > 1.0) {
        // What it keeps of its own momentum once both have pushed on each other. The more
        // that is against how hard the fire pushes out, the narrower the blast.
        const Vec3   own  = v - v_cm;
        const double keep = own.mag() * (1.0 - k);
        if (own.mag() > 1e-3) b.axis = own.unit();
        b.focus  = keep / (keep + 2.0 * b.R);
        b.splash = 0.5 * b.dv / (b.dv + 400.0);
    }

    breakUp(b, v_cm, k, contact);
    burst(b, { b.at, v }, v_cm, k, b.R, (int)(90.0 + 45.0 * std::log(std::clamp(b.R / 10.0, 1.0, 40.0))));
    raiseDust(b);

    if (s.propellant > 1.0 && !b.pieces.empty())
        for (int i = 0, n = 2 + (int)rnd(0, 4.99); i < n; ++i)
            b.pops.push_back({ rnd(0.15, 1.0) * (0.6 + 0.35 * b.t_fire), (int)rnd(0, (double)b.pieces.size() - 0.01) });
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
    for (size_t i = 0, n = 4 + (size_t)rnd(0, 4.99); i < heavy.size() && i < n; ++i) heavy[i]->smokes = true;
}

void Explosions::burst(Blast& b, const Body& at, const Vec3& v_cm, double k, double R, int clouds) {
    const double air = std::max(b.air, 1e-9);
    const bool   main = b.bursts.empty();
    const double focus = main ? b.focus : 0.0, splash = main ? b.splash : 0.0;
    const Vec3   up = at.r.unit();
    const double height = altitudeOf(at.r);
    // No tank fails evenly: some of the fire leaves through a few tears in the hull.
    Vec3 jets[3];
    const int n_jets = 1 + (int)rnd(0, 2.99);
    for (Vec3& j : jets) j = rndDir();

    for (int i = 0; i < clouds; ++i) {
        Cloud c;
        if (i % 5 == 0) {
            // Each clump keeps a different share of the old speed and is stopped by the
            // air over a different distance, which draws a fast burst out along its path.
            const double u = rnd(0, 1), way = rnd(0, 1);
            c.b = { at.r, at.v + (v_cm - at.v) * std::clamp(k * rnd(0.4, 1.6), 0.0, 1.0) };
            c.L = R * (0.6 + 2.1 * u * u) / air;
            double far = std::cbrt(rnd(0.0, 1.0));
            if (way < splash) {             // squeezed out sideways between the two
                const Vec3 d = rndDir();
                c.off = (d - b.axis * d.dot(b.axis)) * (0.5 + 0.9 * far);
            } else if (rnd(0, 1) < focus) { // on along its own path, in a narrowing tongue
                far   = rnd(0, 1);
                c.off = b.axis * (0.2 + 2.1 * far) + rndDir() * (0.42 * (1.15 - far));
                c.L  *= 1.0 + far;
            } else if (main && rnd(0, 1) < 0.24) {
                far   = rnd(0, 1);
                c.off = jets[(int)rnd(0, n_jets - 0.01)] * (0.55 + 0.85 * far) + rndDir() * 0.13;
            } else {
                c.off = rndDir() * (0.74 * far);
            }
            // Big ones in the middle, small ones around them.
            c.size = (float)((0.40 - 0.25 * far) * rnd(0.75, 1.2));
            c.cool = (float)((1.25 - 0.85 * far) * rnd(0.75, 1.2));
        } else {
            c       = b.clouds[b.clouds.size() - i % 5];
            c.off  += rndDir() * (0.95 * c.size);
            c.L    *= rnd(0.9, 1.1);
            c.size *= (float)rnd(0.4, 0.8);
            c.cool *= (float)rnd(0.6, 1.05);
        }
        // The ground throws back what would have gone into it.
        const double down = c.off.dot(up);
        if (height + down * R < 0.0) c.off -= up * (1.7 * down);
        c.born = b.t;
        c.R    = (float)R;
        c.life = (float)(std::min(1.5 * b.t_fire + 7.0, 0.85 * b.life) * rnd(0.7, 1.25));
        c.seed = (float)rnd(0, 60);
        b.clouds.push_back(c);
    }

    const double size = std::clamp(std::sqrt(R / 60.0), 0.35, 1.6);
    Burst p{ at, (v_cm - at.v) * k, b.t, R };
    p.life      = (float)((0.8 + 0.42 * b.t_fire) * (b.air > 0.02 ? 1.0 : 2.2));   // no air to cool them
    p.seed      = (float)rnd(1, 1000);
    p.streamers = (int)((main ? 70 : 14) * size);
    p.sparks    = (int)((main ? 900 : 160) * size);
    p.embers    = main && b.air > 0.02 ? (int)(260 * size) : 0;
    b.bursts.push_back(p);
}

// Close to the ground the blast can't go down, so it runs out along the surface in a
// rolling skirt of fire and dust, furthest the way the rocket was going.
void Explosions::raiseDust(Blast& b) {
    const double h = altitudeOf(b.at), near = std::sqrt(std::max(1.0 - h / (1.2 * b.R), 0.0));
    if (near <= 0.0) return;
    const Vec3 up = b.at.unit(), foot = b.at - up * h;
    const Vec3 drift = (b.core.v - up * b.core.v.dot(up)) * 0.6;
    for (int i = 0; i < 120; ++i) {
        const Vec3   d = rndDir(), out = (d - up * d.dot(up)).unit();
        const double fast = rnd(0.15, 1.0);
        Puff p;
        p.b    = { foot + out * (b.R * (0.15 + 0.5 * fast)), out * (2.0 * b.R * fast * near) + drift * fast };
        p.born = b.t + std::max((p.b.r - b.at).mag() - 0.4 * b.R, 0.0) / (340.0 + 4.5 * b.R);   // when the shock gets there
        p.size = (float)(b.R * rnd(0.12, 0.26) * near);
        p.heat = (float)(1.6 - 0.6 * fast);
        p.life = (float)(rnd(2.0, 4.5) + 0.25 * b.t_fire);
        p.seed = (float)rnd(0, 60);
        p.dust = true;
        b.puffs.push_back(p);
    }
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

        const double gap = 0.035 * b.R / std::cbrt(std::max(b.air, 0.2));
        const Vec3   d   = p.b.r - p.last_puff;
        if (p.smokes && b.air > 0.02 && b.t < 0.8 * b.t_fire + 2.0 && d.mag() > gap) {
            const int n = std::min((int)(d.mag() / gap), 20);
            for (int i = 1; i <= n; ++i) {
                const double big = 0.045 * b.R / std::cbrt(std::max(b.air, 0.2)) * std::clamp(p.size / b.rocket.radius, 0.4, 1.4) * rnd(0.45, 1.3);
                b.puffs.push_back({ { p.last_puff + d * ((i - rnd(0, 1)) / n) + rndDir() * (0.5 * big), rndDir() * rnd(0, 0.03 * b.R) },
                                    b.t, (float)big, 0.9f, (float)rnd(2.0, 6.5), (float)rnd(0, 60), false });
            }
            p.last_puff = p.b.r;
        }
    }

    for (Puff& p : b.puffs) {
        if (b.t < p.born) continue;
        drag(p.b.v, 0.9 * b.R, dt);
        p.b.r += (p.b.v + up * (p.dust ? 0.6 : 1.5)) * dt;
    }

    for (Burst& p : b.bursts) {
        p.fall_v += g * dt;
        p.fall   += p.fall_v * dt;
    }

    double reach = 0;
    for (Cloud& c : b.clouds) {
        const double age = b.t - c.born, grown = swell(age, b.te, b.air);
        const Vec3   off = c.off * (c.R * grown);
        // Hot gas rises, fastest in the middle, which rolls the top into a mushroom.
        const double aside = (off - up * off.dot(up)).mag() / std::max(c.R * grown, 1.0);
        const double lift  = 16.0 * std::exp(-1.2 * age / (b.t_fire * c.cool)) * (1.25 - aside);
        // It draws air in from below and spills out at the top, which makes the cap.
        const Vec3   from = c.b.r + off - b.core.r, out = from - up * from.dot(up);
        const double spill = 0.9 * lift * std::clamp(from.dot(up) / (c.R * 1.2), -0.7, 1.0) / std::max(out.mag(), 0.3 * c.R);
        c.b.v += (g * (1 - floats) + (up * lift + out * spill) * floats) * dt;
        drag(c.b.v, c.L, dt);
        c.b.r += c.b.v * dt;
        reach += ((c.b.r - b.core.r).mag() + c.R * std::min(grown, 3.0)) / b.clouds.size();
    }
    if (b.t < std::max(1.5, 0.8 * b.t_fire)) b.reach = std::max(b.reach, std::min(1.5 * reach, 5.0 * b.R));
    else b.reach = 0;   // it has had its moment, zoom in as you like

    for (Pop& p : b.pops) {
        if (b.t < p.t) continue;
        const Body at = b.pieces[p.piece].b;
        burst(b, at, at.v, 0, b.R * rnd(0.22, 0.45), 15);
        p.t = 1e9;
    }

    std::erase_if(b.puffs, [&](const Puff& p) { return b.t - p.born > p.life; });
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

namespace {

float distance(const RVec3& a, const RVec3& b) { return rmath::length(rmath::sub(a, b)); }

// Colour of the light a fire throws.
void glowOf(float heat, float power, float (&c)[3]) {
    c[0] = power;
    c[1] = power * (0.32f + 0.40f * heat);
    c[2] = power * (0.05f + 0.40f * heat * heat);
}

} // namespace

void Explosions::addGas(const Blast& b, const ViewSpace& view, const RCamera& cam, float share) {
    const float km  = (float)consts::M_TO_KM;
    const float end = (float)std::clamp((b.life - b.t) / 5.0, 0.0, 1.0);
    const RVec3 core = view.at(b.core.r), up = ViewSpace::dir(b.at);
    // With less detail there are fewer, bigger billows. The ones to go shrink away first.
    const float keep = share * (float)b.clouds.size(), wide = 1.0f / std::cbrt(share);

    auto put = [&](const Vec3& r, float radius, const RVec3& inward, float heat, float seed, float roll, float burnt, bool dust) {
        const RVec3 at = view.at(r);
        // Around the camera it opens up, which would only see it from inside.
        const float gap = distance(at, cam.position) / (radius * km);
        burnt = std::max({ burnt, 1.0f - end, 1.0f - smoothstep(1.2f, 2.2f, gap) });
        if (burnt < 1.0f) frame_.gas.push_back({ at, radius * km, inward, heat, seed, roll, burnt, dust ? 1.0f : 0.0f });
    };

    for (size_t i = 0; i < b.clouds.size(); ++i) {
        const Cloud& c = b.clouds[i];
        const float fit = std::clamp(keep - (float)((i * 37) % b.clouds.size()), 0.0f, 1.0f);
        if (fit <= 0.0f) continue;
        const float age = (float)(b.t - c.born), grown = (float)swell(age, b.te, b.air), q = age / (float)(b.t_fire * c.cool);
        const float radius = c.R * c.size * wide * fit * (0.25f + 0.75f * grown + 0.75f * std::sqrt(q) * std::min(1.0f, 4.0f * (float)b.air));
        const Vec3  mid = c.b.r;
        Vec3 r = mid + c.off * (c.R * grown);
        const double low = 0.45 * radius - altitudeOf(r);
        if (low > 0) r += r.unit() * low;
        const float heat  = 1.5f * std::exp(-age / 0.09f) + 0.25f * std::exp(-age / 0.7f) + 0.96f * std::exp(-1.35f * q);
        const float burnt = std::max(smoothstep(0.32f, 1.0f, age / c.life), smoothstep(1.1f, 2.6f, grown));
        // The fire's middle is below the smoke it feeds.
        const RVec3 in = rmath::normalize(rmath::add(rmath::sub(core, view.at(r)), up, -0.25f * (float)b.R * km));
        put(r, radius, in, heat, c.seed, 1.6f * std::log(1.0f + 1.3f * age), burnt, false);
    }
    for (const Puff& p : b.puffs) {
        const float age = (float)(b.t - p.born), q = age / p.life;
        if (age <= 0.0f) continue;
        const float radius = p.size * (p.dust ? 0.4f + 1.9f * std::sqrt(q) : 0.30f + 0.5f * std::min(1.0f, 3.0f * age) + 1.7f * std::sqrt(q));
        const RVec3 in = p.b.v.mag() > 0.1 ? rmath::scaled(ViewSpace::dir(p.b.v), -1.0f) : rmath::scaled(up, -1.0f);
        put(p.b.r, radius, in, p.heat * std::exp(-age * (p.dust ? 1.0f : 1.5f)), p.seed, 0.5f * age, smoothstep(p.dust ? 0.0f : 0.1f, 1.0f, q), p.dust);
    }
}

void Explosions::addWaves(const Blast& b, const ViewSpace& view, const RCamera& cam) {
    const float km = (float)consts::M_TO_KM, R = (float)b.R * km, air = (float)b.air, t = (float)b.t;
    const RVec3 at = view.at(b.at), core = view.at(b.core.r), axis = ViewSpace::dir(b.axis);
    const float end = (float)std::clamp((b.life - b.t) / 5.0, 0.0, 1.0);

    // Shock wave: a sphere of squeezed air.
    const float Rs = shockRadius(b) * km, thin = 2.2f * R / Rs;
    const float shock = std::min(1.0f, thin * std::sqrt(thin)) * std::sqrt(air) * (1.0f - smoothstep(1.5f, 4.0f, t));
    if (shock > 0.015f) {
        frame_.waves.push_back({ at, Rs, shock });
        // Gone before it reaches the camera, which would sit inside its wire.
        const float clear = smoothstep(1.0f, 1.5f, distance(at, cam.position) / Rs);
        if (clear > 0.0f) frame_.shells.push_back({ at, Rs, axis, 0.0f, shock * clear, 0.0f, 0.0f, false });
    }

    // With no air to hold it the gas leaves as thin bubbles, drawn out along its momentum.
    const float vac = 1.0f - smoothstep(0.0f, 0.22f, air);
    if (vac <= 0.0f) return;
    constexpr float speed[3] = { 0.13f, 0.42f, 1.15f };
    for (int i = 0; i < 3; ++i) {
        const float grown = 0.4f + speed[i] * (float)swell(t, b.te, b.air), radius = R * grown;
        const float clear = smoothstep(0.9f, 1.6f, distance(core, cam.position) / radius);
        const float power = vac * end * clear * smoothstep(0.05f, 0.5f, t) * smoothstep(0.3f, 1.4f, grown) * std::min(1.0f, std::pow(3.6f / grown, 1.1f));
        if (power < 0.01f) continue;
        frame_.shells.push_back({ core, radius, axis, 1.1f * (float)b.focus, power, (0.72f - 0.16f * i) * std::exp(-t / (float)(b.te * (22.0 - 8.0 * i))),
                                  (float)(b.rocket.id % 17) + 5.3f * i, true });
    }
}

void Explosions::addBursts(const Blast& b, const ViewSpace& view, const RCamera& cam, float share) {
    const float km = (float)consts::M_TO_KM;
    const RVec3 ahead = rmath::normalize(rmath::sub(cam.target, cam.position));
    const float wide = std::tan(cam.fovy * 0.00872665f);
    auto turned = [](const Vec3& v) { return toF(ViewSpace::turn(v)); };

    for (const Burst& p : b.bursts) {
        const float age = (float)(b.t - p.born), q = age / p.life;
        const bool  main = &p == &b.bursts.front();
        const Vec3  g = p.fall_v / std::max(b.t - p.born, 1e-6);
        ExplosionFrame::Sparks s;
        s.at     = view.at(p.b.r);
        s.core   = view.at(b.core.r);
        s.v      = turned(p.b.v);
        s.v_core = turned(b.core.v);
        s.kick   = turned(p.kick);
        s.fall   = turned(p.fall);
        s.axis   = ViewSpace::dir(b.axis);
        s.focus  = main ? (float)b.focus : 0.0f;
        s.splash = main ? (float)b.splash : 0.0f;
        s.up     = ViewSpace::dir(p.b.r);
        s.height = (float)altitudeOf(p.b.r);
        s.core_height = (float)altitudeOf(b.core.r);
        s.g      = std::max((float)g.mag(), 1e-3f);
        s.air    = (float)b.air;
        s.scatter = main ? (float)std::min(0.12 * b.dv, 400.0) : 0.0f;
        s.age    = age;
        s.life   = p.life;
        s.R      = (float)p.R;
        s.seed   = p.seed;
        s.streamers = q < 1.25f ? (int)std::ceil(p.streamers * share) : 0;
        s.sparks    = q < 0.65f ? (int)std::ceil(p.sparks * share) : 0;
        s.embers    = q < 3.0f && share > 0.4f ? (int)(p.embers * share) : 0;
        if (s.streamers + s.sparks + s.embers > 0) frame_.sparks.push_back(s);

        // Flash: a burst of rays, never smaller than a bright star so a far one still shows.
        if (age > 0.6f) continue;
        const float level = std::exp(-age / 0.10f);
        const RVec3 c = view.at(p.b.r + b.core.v * age);
        const float d = distance(c, cam.position);
        const float len = std::max((float)p.R * km * 1.9f, d * wide * 0.05f) * (0.5f + 2.0f * age);
        for (int i = 0; i < 44; ++i) {
            const float z = 1.0f - 2.0f * (i + 0.5f) / 44, r = std::sqrt(1.0f - z * z), a = 2.399963f * i;
            const RVec3 way = { r * std::cos(a), z, r * std::sin(a) };
            const float l = len * (0.45f + 0.55f * std::fabs(std::sin(i * 12.9f + p.seed)));
            frame_.lines.push_back({ c, { 255, 236, 200, (unsigned char)(255.0f * level) } });
            frame_.lines.push_back({ rmath::add(c, way, l), { 255, 150, 60, 0 } });
        }
        if (rmath::dot(rmath::sub(c, cam.position), ahead) > 0.0f)
            frame_.dim = std::min(frame_.dim, 1.0f - 0.6f * level * std::min(1.0f, 1.6f * (float)p.R * km / (d * wide)));
        ExplosionFrame::Light flash{ c, 0.8f * (float)p.R * km, {} };
        glowOf(1.0f, 7.0f * level, flash.color);
        frame_.lights.push_back(flash);
    }
}

void Explosions::addPieces(const Blast& b, const ViewSpace& view) {
    const float end = std::min(1.0f, (float)(b.life - b.t) / 3.0f);
    for (const Piece& p : b.pieces) {
        const RMat4 turn = rmath::mul(rmath::viewBasis((float)consts::M_TO_KM), rmath::fromQuat(p.q.w, p.q.x, p.q.y, p.q.z));
        const RVec3 c = view.at(p.b.r);
        frame_.pieces.push_back({ b.first_shape + p.shape, &b.shapes[p.shape], rmath::mul(rmath::translate(c), turn), c,
                                  p.size * (float)consts::M_TO_KM, p.heat * std::exp(-(float)b.t / p.cool), end });
    }
}

const ExplosionFrame* Explosions::Build(const ViewSpace& view, const RCamera& cam, const RVec3* sun, int selected) {
    if (blasts_.empty()) return nullptr;
    frame_.pieces.clear();
    frame_.gas.clear();
    frame_.shells.clear();
    frame_.sparks.clear();
    frame_.lines.clear();
    frame_.lights.clear();
    frame_.waves.clear();
    frame_.dim = 1.0f;
    frame_.up  = ViewSpace::dir(blasts_.back().at);
    frame_.day = sun ? smoothstep(-0.12f, 0.15f, rmath::dot(*sun, ViewSpace::dir(blasts_.back().at))) : 0.7f;

    // Detail follows size on screen, within a budget that the one being watched gets first pick of.
    const float wide = std::tan(cam.fovy * 0.00872665f), km = (float)consts::M_TO_KM;
    std::vector<float> share;
    float want = 0.0f, first = 0.0f;
    for (const Blast& b : blasts_) {
        const float grown = std::min(1.5f, 0.3f + (float)swell(b.t, b.te, b.air));
        const float size  = (float)b.R * km * grown / std::max(distance(view.at(b.core.r), cam.position) * wide, 1e-6f);
        const bool  own   = b.rocket.id == selected;
        share.push_back(own ? 1.0f : std::clamp(5.0f * size, 0.15f, 1.0f));
        (own ? first : want) += share.back() * (float)b.clouds.size();
    }
    const float squeeze = std::min(1.0f, (kMaxGas - first) / std::max(want, 1.0f));

    for (size_t i = 0; i < blasts_.size(); ++i) {
        const Blast& b = blasts_[i];
        const float detail = b.rocket.id == selected ? share[i] : std::max(share[i] * squeeze, 0.1f);
        addGas(b, view, cam, detail);
        addWaves(b, view, cam);
        addBursts(b, view, cam, detail);
        addPieces(b, view);

        // The fire lights up what is around it. In vacuum it's over as soon as it has spread.
        const float t = (float)b.t, grown = (float)swell(t, b.te, b.air);
        const float heat = std::exp(-1.1f * t / (float)b.t_fire) / (1.0f + std::max(0.0f, grown - 1.0f) * 1.5f);
        const float flicker = 1.0f + 0.10f * std::sin(t * 17.0f + b.rocket.id) + 0.07f * std::sin(t * 41.0f);
        ExplosionFrame::Light l{ view.at(b.core.r), (float)b.R * km * std::min(0.3f + 0.6f * grown, 1.2f), {} };
        glowOf(0.75f * heat, 1.9f * heat * flicker, l.color);
        if (l.color[0] > 0.01f) frame_.lights.push_back(l);
    }

    // Only the strongest few of these count. The next one down is taken off them all, so none pops in.
    auto strongest = [](auto& all, size_t most, auto strength, auto scale) {
        std::sort(all.begin(), all.end(), [&](const auto& x, const auto& y) { return strength(x) > strength(y); });
        if (all.size() <= most) return;
        const float floor = strength(all[most]);
        all.resize(most);
        for (auto& x : all) scale(x, 1.0f - floor / std::max(strength(x), 1e-9f));
    };
    auto near = [&](const RVec3& c, float size) { const float d = distance(c, cam.position); return size * size / (d * d + size * size); };
    strongest(frame_.lights, kMaxLights, [&](const ExplosionFrame::Light& l) { return l.color[0] * near(l.center, l.size); },
              [](ExplosionFrame::Light& l, float k) { for (float& c : l.color) c *= k; });
    strongest(frame_.waves, kMaxWaves, [](const ExplosionFrame::Wave& w) { return w.power; }, [](ExplosionFrame::Wave& w, float k) { w.power *= k; });
    strongest(frame_.shells, kMaxShells, [&](const ExplosionFrame::Shell& x) { return x.power * near(x.center, x.radius); },
              [](ExplosionFrame::Shell& x, float k) { x.power *= k; });
    return &frame_;
}

}
