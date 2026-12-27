#pragma once

#include "scene_context.hpp"
#include <random>
#include <vector>

// What is left of a rocket after it blows up. Only for show: the sim keeps flying
// the dead rocket as if nothing happened, so from the moment of the explosion the
// renderer follows this wreck instead.
//
// The hull breaks into its own panels, nose, bell and fins. Two rockets that hit
// each other trade momentum: a slow bump leaves one shared cloud, a fast one lets
// both clouds carry on nearly along their old paths. Air stops the gas, feeds the
// smoke and carries the shock wave; in vacuum everything just keeps going.
//
// Runs no faster than real time, however fast the sim is going.

namespace renderer {

class Explosions {
public:
    /**
     * @brief starts, advances and ends explosions, and moves each dead rocket to where its
     *        wreck is. Rockets the sim has already deleted stay in the list until their wreck is gone.
     * @param rockets rockets this frame (ECEF), changed in place
     * @param selected id of the rocket being watched
     * @param dt wall time since the last frame (s)
     */
    void Update(std::vector<RocketSnapshot>& rockets, int selected, double dt);

    /**
     * @brief how much room the camera should leave for a rocket's explosion
     * @param id the rocket
     * @return radius around the wreck (m), 0 if it isn't exploding
     */
    double Reach(int id) const;

    // Jolts the camera as a shock wave passes it.
    void Shake(RCamera& cam, const ViewSpace& view) const;

    void Draw(const Scene& s);

private:
    struct Body { Vec3 r, v; };   // ECEF (m), relative to the air (m/s)

    struct Piece {
        Body   b;
        Quat   q;
        Vec3   w;               // body frame (rad/s)
        int    shape;
        double beta;            // ballistic coefficient (kg/m^2)
        float  size, heat, cool;
        bool   smokes;
        Vec3   last_puff{};
    };
    // One billow of burning gas. It drifts as a body and swells away from it.
    struct Cloud {
        Body   b;
        Vec3   dir;
        double L;               // distance the air stops it in (m)
        double born;
        float  R, spread, size, cool, seed;
    };
    struct Spark { Body b; double beta, born; float life; };
    struct Smoke { Vec3 r, axis; double born; float seed; };
    struct Pop   { double t; int piece; };   // a tank that goes off late
    struct Flash { Body b; double born; float R; };

    struct Blast {
        RocketSnapshot rocket;  // as it was when it exploded
        double t = 0, life = 0; // s
        Body   core;            // middle of the fireball, what the camera follows
        Vec3   at;              // where it went off
        Vec3   axis{};          // direction of the other rocket's motion, 0 if there was none
        double dv = 0;          // closing speed (m/s)
        double R = 0;           // fireball radius at sea level (m)
        double t_fire = 0;      // how long it burns (s)
        double te = 0;          // time to swell to R (s)
        double air = 0;         // density / sea level
        double reach = 0;       // m
        std::vector<Mesh>  shapes;
        unsigned           first_shape = 0;   // unique id of shapes[0]
        std::vector<Piece> pieces;
        std::vector<Cloud> clouds;
        std::vector<Spark> sparks;
        std::vector<Smoke> smoke;
        std::vector<Pop>   pops;
        std::vector<Flash> flashes;
    };

    void ignite(const RocketSnapshot& s, const RocketSnapshot* other);
    void breakUp(Blast& b, const Vec3& v_cm, double k, const Vec3& contact);
    void burst(Blast& b, const Body& at, const Vec3& v_cm, double k, double R, int clouds, int sparks);
    void advance(Blast& b, double dt);
    float shockRadius(const Blast& b) const { return (float)(0.5 * b.R + 340.0 * b.t); }

    void drawLines(const Scene& s, const Blast& b);
    void ring(const RVec3& c, const RVec3& e1, const RVec3& e2, float r, RColor col, float rough, float seed);

    double rnd(double lo, double hi) { return std::uniform_real_distribution<double>(lo, hi)(rng_); }
    Vec3   rndDir();

    std::vector<Blast> blasts_;
    std::vector<int>   seen_;          // exploded rockets already handled
    double   sim_t_ = 0;
    unsigned next_shape_ = 1;
    std::mt19937   rng_{ 7 };
    ExplosionFrame frame_;             // reused every frame
};

}
