// Particles and trails: built-in components simulated by the engine every tick (deterministic: each
// emitter has its own seeded RNG) and drawn as camera-facing effect quads (HDR colors, additive glow).
//
// ParticleEmitter: continuous `rate` and/or bursts (`burst` field or particle_burst(entity, origin, n,
// color)), random directions scaled by `speed`, plus `velocity`, `drag` and `gravity`.
// Trail: records the entity's position each tick and draws a tapered ribbon that fades over `lifetime`.
// Particle and trail state lives in the engine (it survives hot reload; reset clears it).
#pragma once

#include "render/renderer.h"
#include "world/world.h"

#include <gamic/game_api.h>
#include <gamic/math.h>

#include <cstdint>
#include <map>
#include <vector>

namespace gamic {

class Effects
{
public:
    // Drops every particle, trail and queued burst (scene reset, load_state).
    void reset()
    {
        pools_.clear();
        trails_.clear();
        pending_.clear();
    }

    // Queues count particles of color at origin for the emitter entity; they are spawned in the next step,
    // in call order, using the emitter's speed, size and lifetime.
    void burst(GamicEntity emitter, Vec3 origin, uint32_t count, GamicColor color);

    // Advances every ParticleEmitter and Trail by dt seconds. time: the simulation time in seconds after this
    // step (trail points are stamped with it).
    void step(World& world, double dt, double time);

    // Draws particles as quads facing the camera and trails as ribbons. camera_pos, camera_right, camera_up:
    // the camera's position and axes in world space; time: the frame's simulation time, for trail fading.
    void render(World& world, Renderer& renderer, Vec3 camera_pos, Vec3 camera_right, Vec3 camera_up,
                double time) const;

private:
    struct Particle
    {
        Vec3 pos;
        Vec3 vel;
        GamicColor color;
        float life;     // 1 when spawned, 0 when gone
        float max_life; // seconds
        float size;
    };
    struct Pool
    {
        std::vector<Particle> particles;
        uint64_t rng = 0;
        double carry = 0; // the fraction of a particle `rate` has built up
    };
    struct TrailPoint
    {
        Vec3 pos;
        double time;
    };
    struct Burst
    {
        GamicEntity emitter;
        Vec3 origin;
        uint32_t count;
        GamicColor color;
    };

    void forget_removed(const World& world);
    void step_emitter(World& world, GamicEntity entity, GamicParticleEmitter& emitter, double dt);
    void step_trail(World& world, GamicEntity entity, GamicTrail& trail, double time);
    void spawn(Pool& pool, const GamicParticleEmitter& emitter, Vec3 origin, uint32_t count,
               GamicColor color);
    static void build_particle_quads(const Pool& pool, Vec3 camera_right, Vec3 camera_up,
                                     std::vector<FxVertex>& out);
    static void build_trail_quads(const std::vector<TrailPoint>& points, const GamicTrail& trail,
                                  Vec3 camera_pos, double time, std::vector<FxVertex>& out);

    std::map<GamicEntity, Pool> pools_;
    std::map<GamicEntity, std::vector<TrailPoint>> trails_;
    std::vector<Burst> pending_;
};

} // namespace gamic
