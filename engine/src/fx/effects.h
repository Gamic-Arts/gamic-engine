// Particles and trails: built-in components simulated by the engine every tick (deterministic: each
// emitter has its own seeded RNG) and drawn as camera-facing effect quads (HDR colors, additive glow).
//
// ParticleEmitter: continuous `rate` and/or bursts (`burst` field or particle_burst(entity, origin, n,
// color)), random directions scaled by `speed`, plus `velocity`, `drag` and `gravity`.
// Trail: records the entity's position each tick and draws a tapered ribbon that fades over `lifetime`.
// Particle and trail state lives in the engine (it survives hot reload; reset clears it).
#pragma once

#include "world/world.h"

#include <gamic/game_api.h>
#include <gamic/math.h>

#include <cstdint>
#include <map>
#include <vector>

namespace gamic {

class Renderer;

class Effects
{
  public:
    void reset()
    {
        pools_.clear();
        trails_.clear();
        pending_.clear();
    }
    // Queue a burst at `origin` for the emitter entity (applied in the next step, in call order).
    void burst(GamicEntity emitter, Vec3 origin, uint32_t count, GamicColor color);
    void step(World& world, double dt, double time);
    // Draw at render time; `camera` is the camera transform (for billboards), `time` the frame time.
    void render(World& world, Renderer& renderer, Vec3 camera_pos, Vec3 camera_right, Vec3 camera_up,
                double time) const;

  private:
    struct Particle
    {
        Vec3 pos, vel;
        GamicColor color;
        float life;     // 1 -> 0
        float max_life; // seconds
        float size;
    };
    struct Pool
    {
        std::vector<Particle> particles;
        uint64_t rng = 0;
        double carry = 0; // fractional particles from `rate`
    };
    struct TrailPoint
    {
        Vec3 pos;
        double t;
    };
    struct Burst
    {
        GamicEntity emitter;
        Vec3 origin;
        uint32_t count;
        GamicColor color;
    };
    void spawn(Pool& pool, const GamicParticleEmitter& em, Vec3 origin, uint32_t count, GamicColor color);

    std::map<GamicEntity, Pool> pools_;
    std::map<GamicEntity, std::vector<TrailPoint>> trails_;
    std::vector<Burst> pending_;
};

} // namespace gamic
