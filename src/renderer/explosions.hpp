#pragma once

#include "scene_context.hpp"
#include <cmath>
#include <random>
#include <vector>

// What is left of a rocket after it blows up. Only for show: the sim keeps flying
// the dead rocket as if nothing happened, so from the moment of the explosion the
// renderer follows this wreck instead.
//
// The hull breaks into its own panels, nose, bell and fins. Two rockets that hit each
// other trade momentum: a slow bump leaves one shared cloud that carries on with their
// combined momentum, a fast one throws each rocket's fire and wreckage on along its own
// path, and the lighter rocket is swept along by the heavier. Air stops the gas, feeds
// the smoke and carries the shock wave; in vacuum everything just keeps going.
//
// Billows, smoke and wreckage are moved here. Sparks fly by formula on the GPU.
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

    /**
     * @brief works out what there is to draw this frame
     * @param view the scene's frame
     * @param cam camera, for the level of detail
     * @param sun direction to the sun (view space), null if unknown
     * @param selected id of the rocket being watched, which always gets full detail
     * @return the frame, valid until the next call, null when nothing is exploding
     */
    const ExplosionFrame* Build(const ViewSpace& view, const RCamera& cam, const RVec3* sun, int selected);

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
        Vec3   off;             // where it swells to from its body, in fireball radii
        double L;               // distance the air stops it in (m)
        double born;
        float  R, size, cool, life, seed;
    };
    struct Puff  { Body b; double born; float size, heat, life, seed; bool dust; };
    struct Pop   { double t; int piece; };   // a tank that goes off late
    // One bang: the start of its sparks and its flash.
    struct Burst {
        Body   b;
        Vec3   kick;            // change of velocity in the crash (m/s)
        double born, R;
        Vec3   fall{}, fall_v{};
        float  life, seed;
        int    streamers, sparks, embers;
    };

    struct Blast {
        RocketSnapshot rocket;  // as it was when it exploded
        double t = 0, life = 0; // s
        Body   core;            // middle of the fireball, what the camera follows
        Vec3   at;              // where it went off
        double dv = 0;          // closing speed (m/s), 0 if it hit nothing
        Vec3   axis{ 0, 0, 1 }; // where its own momentum throws it, seen from their shared centre of mass
        double focus = 0;       // [0,1] how much of it goes that way
        double splash = 0;      // [0,1] how much is squeezed out sideways
        double R = 0;           // fireball radius at sea level (m)
        double t_fire = 0;      // how long it burns (s)
        double te = 0;          // time to swell to R (s)
        double air = 0;         // density / sea level
        double reach = 0;       // m
        std::vector<Mesh>  shapes;
        unsigned           first_shape = 0;   // unique id of shapes[0]
        std::vector<Piece> pieces;
        std::vector<Cloud> clouds;
        std::vector<Puff>  puffs;   // smoke trails, and dust off the ground
        std::vector<Pop>   pops;
        std::vector<Burst> bursts;  // the first is the main one
    };

    void ignite(const RocketSnapshot& s, const RocketSnapshot* other);
    void breakUp(Blast& b, const Vec3& v_cm, double k, const Vec3& contact);
    void burst(Blast& b, const Body& at, const Vec3& v_cm, double k, double R, int clouds);
    void raiseDust(Blast& b);
    void advance(Blast& b, double dt);
    float shockRadius(const Blast& b) const { return (float)(0.4 * b.R + 0.9 * b.R * (1.0 - std::exp(-5.0 * b.t)) + 340.0 * b.t); }

    void addGas(const Blast& b, const ViewSpace& view, const RCamera& cam, float share);
    void addWaves(const Blast& b, const ViewSpace& view, const RCamera& cam);
    void addBursts(const Blast& b, const ViewSpace& view, const RCamera& cam, float share);
    void addPieces(const Blast& b, const ViewSpace& view);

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
