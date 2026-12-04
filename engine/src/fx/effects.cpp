// Particle emitters and trails: simulation each tick and the quads drawn for them (see effects.h).
#include "fx/effects.h"

#include "render/renderer.h"

#include <gamic/game.h>

#include <algorithm>
#include <cmath>

namespace gamic {
namespace {

constexpr size_t kMaxTrailPoints = 64;
constexpr float kTrailTaper = 0.7f; // width falls off as (1 - age)^kTrailTaper: thick until near the end
constexpr float kQuadUvs[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};

// The next number in [0, 1) from a SplitMix64 state: small, fast and deterministic, one state per emitter.
double next01(uint64_t& state)
{
    uint64_t mixed = (state += 0x9e3779b97f4a7c15ULL);
    mixed = (mixed ^ (mixed >> 30)) * 0xbf58476d1ce4e5b9ULL;
    mixed = (mixed ^ (mixed >> 27)) * 0x94d049bb133111ebULL;
    mixed ^= mixed >> 31;
    return static_cast<double>(mixed >> 11) * (1.0 / 9007199254740992.0);
}

// A uniformly random unit vector (a random height, then a random angle around the Y axis).
Vec3 random_direction(uint64_t& state)
{
    const double height = next01(state) * 2 - 1;
    const double angle = next01(state) * 2 * 3.141592653589793;
    const double radius = std::sqrt(1 - height * height);
    return {static_cast<float>(radius * std::cos(angle)), static_cast<float>(height),
            static_cast<float>(radius * std::sin(angle))};
}

void push_quad(std::vector<FxVertex>& out, const Vec3 (&corners)[4], const float (&uvs)[4][2],
               GamicColor color, const float (&alphas)[4])
{
    for (int i = 0; i < 4; ++i)
    {
        out.push_back({corners[i].x, corners[i].y, corners[i].z, uvs[i][0], uvs[i][1], color.r, color.g,
                       color.b, alphas[i]});
    }
}

} // namespace

void Effects::burst(GamicEntity emitter, Vec3 origin, uint32_t count, GamicColor color)
{
    if (count)
    {
        pending_.push_back({emitter, origin, count, color});
    }
}

void Effects::spawn(Pool& pool, const GamicParticleEmitter& emitter, Vec3 origin, uint32_t count,
                    GamicColor color)
{
    const uint32_t capacity = std::max<uint32_t>(1, emitter.max_particles);
    for (uint32_t spawned = 0; spawned < count; ++spawned)
    {
        Particle particle;
        particle.pos = origin;
        const Vec3 direction = random_direction(pool.rng); // draws come in this order: keeps runs repeatable
        const float speed = emitter.speed * static_cast<float>(0.3 + 0.7 * next01(pool.rng));
        particle.vel = direction * speed + Vec3(emitter.velocity);
        particle.color = color;
        particle.life = 1;
        particle.max_life =
            std::max(0.01f, emitter.lifetime * static_cast<float>(0.5 + 0.5 * next01(pool.rng)));
        particle.size = emitter.size * static_cast<float>(0.5 + next01(pool.rng));
        if (pool.particles.size() >= capacity)
        {
            pool.particles.erase(pool.particles.begin()); // full: the oldest makes room
        }
        pool.particles.push_back(particle);
    }
}

void Effects::forget_removed(const World& world)
{
    const GamicComponentId emitter_id = component_id<GamicParticleEmitter>();
    const GamicComponentId trail_id = component_id<GamicTrail>();
    for (auto it = pools_.begin(); it != pools_.end();)
    {
        it = world.get(it->first, emitter_id) ? std::next(it) : pools_.erase(it);
    }
    for (auto it = trails_.begin(); it != trails_.end();)
    {
        it = world.get(it->first, trail_id) ? std::next(it) : trails_.erase(it);
    }
}

void Effects::step_emitter(World& world, GamicEntity entity, GamicParticleEmitter& emitter, double dt)
{
    Pool& pool = pools_[entity];
    if (pool.rng == 0)
    {
        pool.rng = 0x51ed2701ULL * (static_cast<uint64_t>(emitter.seed) + 1) + entity_index(entity);
    }
    const auto* transform =
        static_cast<const GamicTransform*>(world.get(entity, component_id<GamicTransform>()));
    const Vec3 origin = transform ? Vec3(transform->position) : Vec3{};

    const auto seconds = static_cast<float>(dt);
    const float drag = std::exp(-emitter.drag * seconds);
    for (Particle& particle : pool.particles)
    {
        particle.life -= seconds / particle.max_life;
        particle.vel = particle.vel * drag;
        particle.vel.y -= emitter.gravity * seconds;
        particle.pos += particle.vel * seconds;
    }
    std::erase_if(pool.particles, [](const Particle& particle) { return particle.life <= 0; });

    // Emit in a fixed order: the continuous rate, the component's one-shot burst, then queued bursts.
    pool.carry += static_cast<double>(emitter.rate) * dt;
    const auto due = static_cast<uint32_t>(pool.carry);
    pool.carry -= due;
    if (emitter.emitting)
    {
        spawn(pool, emitter, origin, due, emitter.color);
    }
    if (emitter.burst)
    {
        spawn(pool, emitter, origin, emitter.burst, emitter.color);
        emitter.burst = 0;
    }
    for (const Burst& queued : pending_)
    {
        if (queued.emitter == entity)
        {
            spawn(pool, emitter, queued.origin, queued.count, queued.color);
        }
    }
    emitter.alive = static_cast<uint32_t>(pool.particles.size());
}

void Effects::step_trail(World& world, GamicEntity entity, GamicTrail& trail, double time)
{
    std::vector<TrailPoint>& points = trails_[entity];
    if (trail.clear)
    {
        points.clear();
        trail.clear = false;
    }
    const auto* transform =
        static_cast<const GamicTransform*>(world.get(entity, component_id<GamicTransform>()));
    if (transform)
    {
        const Vec3 pos = transform->position;
        if (points.empty() || length(points.back().pos - pos) > std::max(0.001f, trail.min_distance))
        {
            points.push_back({pos, time});
        }
    }
    while (!points.empty() &&
           (points.size() > kMaxTrailPoints || time - points.front().time > trail.lifetime))
    {
        points.erase(points.begin());
    }
    trail.points = static_cast<uint32_t>(points.size());
}

void Effects::step(World& world, double dt, double time)
{
    forget_removed(world);
    world.each(component_id<GamicParticleEmitter>(), [&](GamicEntity entity, void* data)
    { step_emitter(world, entity, *static_cast<GamicParticleEmitter*>(data), dt); });
    pending_.clear();
    world.each(component_id<GamicTrail>(), [&](GamicEntity entity, void* data)
    { step_trail(world, entity, *static_cast<GamicTrail*>(data), time); });
}

void Effects::build_particle_quads(const Pool& pool, Vec3 camera_right, Vec3 camera_up,
                                   std::vector<FxVertex>& out)
{
    for (const Particle& particle : pool.particles)
    {
        const float half_size = particle.size * 0.5f;
        const Vec3 right = camera_right * half_size;
        const Vec3 up = camera_up * half_size;
        const Vec3 corners[4] = {particle.pos - right + up, particle.pos + right + up,
                                 particle.pos + right - up, particle.pos - right - up};
        const float alpha = particle.color.a * std::max(0.0f, particle.life);
        push_quad(out, corners, kQuadUvs, particle.color, {alpha, alpha, alpha, alpha});
    }
}

void Effects::build_trail_quads(const std::vector<TrailPoint>& points, const GamicTrail& trail,
                                Vec3 camera_pos, double time, std::vector<FxVertex>& out)
{
    const size_t last = points.size() - 1;
    // the ribbon's sideways direction at a point: across its direction of travel, facing the camera
    auto side_at = [&](size_t index)
    {
        Vec3 tangent = points[std::min(last, index + 1)].pos - points[index ? index - 1 : 0].pos;
        if (dot(tangent, tangent) < 1e-8f)
        {
            tangent = {0, 0, 1};
        }
        return normalize_or_zero(cross(tangent, camera_pos - points[index].pos));
    };
    // 1 for a point stamped now, 0 for one as old as the trail's lifetime
    auto freshness = [&](size_t index)
    {
        const auto age = static_cast<float>((time - points[index].time) / std::max(0.01f, trail.lifetime));
        return std::max(0.0f, 1 - age);
    };
    for (size_t index = 0; index < last; ++index)
    {
        const float fresh_start = freshness(index);
        const float fresh_end = freshness(index + 1);
        const Vec3 side_start = side_at(index) * (trail.width * std::pow(fresh_start, kTrailTaper));
        const Vec3 side_end = side_at(index + 1) * (trail.width * std::pow(fresh_end, kTrailTaper));
        const Vec3 start = points[index].pos;
        const Vec3 end = points[index + 1].pos;
        const Vec3 corners[4] = {start + side_start, end + side_end, end - side_end, start - side_start};
        // the texture runs along the whole ribbon: v goes 0 at the oldest point to 1 at the newest
        const float v_start = static_cast<float>(index) / static_cast<float>(last);
        const float v_end = static_cast<float>(index + 1) / static_cast<float>(last);
        const float uvs[4][2] = {{0, v_start}, {0, v_end}, {1, v_end}, {1, v_start}};
        const float alpha_start = fresh_start * trail.color.a;
        const float alpha_end = fresh_end * trail.color.a;
        push_quad(out, corners, uvs, trail.color, {alpha_start, alpha_end, alpha_end, alpha_start});
    }
}

void Effects::render(World& world, Renderer& renderer, Vec3 camera_pos, Vec3 camera_right, Vec3 camera_up,
                     double time) const
{
    const GamicComponentId emitter_id = component_id<GamicParticleEmitter>();
    const GamicComponentId trail_id = component_id<GamicTrail>();
    std::vector<FxVertex> vertices;
    for (const auto& [entity, pool] : pools_)
    {
        const auto* emitter = static_cast<const GamicParticleEmitter*>(world.get(entity, emitter_id));
        if (!emitter || pool.particles.empty())
        {
            continue;
        }
        vertices.clear();
        build_particle_quads(pool, camera_right, camera_up, vertices);
        renderer.draw_fx_quads(vertices.data(), static_cast<uint32_t>(vertices.size() / 4),
                               emitter->texture.id,
                               emitter->additive ? BlendMode::Additive : BlendMode::Alpha);
    }
    for (const auto& [entity, points] : trails_)
    {
        const auto* trail = static_cast<const GamicTrail*>(world.get(entity, trail_id));
        if (!trail || points.size() < 2)
        {
            continue;
        }
        vertices.clear();
        build_trail_quads(points, *trail, camera_pos, time, vertices);
        renderer.draw_fx_quads(vertices.data(), static_cast<uint32_t>(vertices.size() / 4), trail->texture.id,
                               trail->additive ? BlendMode::Additive : BlendMode::Alpha);
    }
}

} // namespace gamic
