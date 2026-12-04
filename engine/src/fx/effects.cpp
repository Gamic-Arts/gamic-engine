#include "fx/effects.h"

#include "render/renderer.h"

#include <gamic/game.h>

#include <algorithm>
#include <cmath>

namespace gamic {
namespace {

// SplitMix64 -> [0, 1): small, deterministic, per-emitter.
double next01(uint64_t& s)
{
    uint64_t z = (s += 0x9e3779b97f4a7c15ULL);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    z ^= z >> 31;
    return static_cast<double>(z >> 11) * (1.0 / 9007199254740992.0);
}

Vec3 random_direction(uint64_t& s)
{
    const double u = next01(s) * 2 - 1, th = next01(s) * 2 * 3.141592653589793;
    const double r = std::sqrt(1 - u * u);
    return {static_cast<float>(r * std::cos(th)), static_cast<float>(u),
            static_cast<float>(r * std::sin(th))};
}

} // namespace

void Effects::burst(GamicEntity emitter, Vec3 origin, uint32_t count, GamicColor color)
{
    if (count)
    {
        pending_.push_back({emitter, origin, count, color});
    }
}

void Effects::spawn(Pool& pool, const GamicParticleEmitter& em, Vec3 origin, uint32_t count, GamicColor color)
{
    const uint32_t cap = std::max<uint32_t>(1, em.max_particles);
    for (uint32_t n = 0; n < count; ++n)
    {
        Particle p;
        p.pos = origin;
        p.vel = random_direction(pool.rng) * (em.speed * static_cast<float>(0.3 + 0.7 * next01(pool.rng))) +
                Vec3(em.velocity);
        p.color = color;
        p.life = 1;
        p.max_life = std::max(0.01f, em.lifetime * static_cast<float>(0.5 + 0.5 * next01(pool.rng)));
        p.size = em.size * static_cast<float>(0.5 + next01(pool.rng));
        if (pool.particles.size() >= cap)
        {
            pool.particles.erase(pool.particles.begin()); // oldest goes
        }
        pool.particles.push_back(p);
    }
}

void Effects::step(World& world, double dt, double time)
{
    const GamicComponentId kT = component_id<GamicTransform>();
    const GamicComponentId kEm = component_id<GamicParticleEmitter>();
    const GamicComponentId kTrail = component_id<GamicTrail>();
    const float fdt = static_cast<float>(dt);

    // Forget state of entities that lost their component (or died).
    for (auto it = pools_.begin(); it != pools_.end();)
    {
        it = world.get(it->first, kEm) ? std::next(it) : pools_.erase(it);
    }
    for (auto it = trails_.begin(); it != trails_.end();)
    {
        it = world.get(it->first, kTrail) ? std::next(it) : trails_.erase(it);
    }

    world.each(kEm, [&](GamicEntity e, void* data)
    {
        auto& em = *static_cast<GamicParticleEmitter*>(data);
        Pool& pool = pools_[e];
        if (pool.rng == 0)
        {
            pool.rng = 0x51ed2701ULL * (static_cast<uint64_t>(em.seed) + 1) + entity_index(e);
        }
        const auto* t = static_cast<const GamicTransform*>(world.get(e, kT));
        const Vec3 origin = t ? Vec3(t->position) : Vec3{};
        // Simulate existing particles.
        const float drag = std::exp(-em.drag * fdt);
        for (Particle& p : pool.particles)
        {
            p.life -= fdt / p.max_life;
            p.vel = p.vel * drag;
            p.vel.y -= em.gravity * fdt;
            p.pos += p.vel * fdt;
        }
        pool.particles.erase(std::remove_if(pool.particles.begin(), pool.particles.end(),
                                            [](const Particle& p) { return p.life <= 0; }),
                             pool.particles.end());
        // Emit: continuous rate, the component's one-shot burst, then queued particle_burst calls.
        pool.carry += static_cast<double>(em.rate) * dt;
        const auto n = static_cast<uint32_t>(pool.carry);
        pool.carry -= n;
        if (em.emitting)
        {
            spawn(pool, em, origin, n, em.color);
        }
        if (em.burst)
        {
            spawn(pool, em, origin, em.burst, em.color), em.burst = 0;
        }
        for (const Burst& b : pending_)
        {
            if (b.emitter == e)
            {
                spawn(pool, em, b.origin, b.count, b.color);
            }
        }
        em.alive = static_cast<uint32_t>(pool.particles.size());
    });
    pending_.clear();

    world.each(kTrail, [&](GamicEntity e, void* data)
    {
        auto& tr = *static_cast<GamicTrail*>(data);
        std::vector<TrailPoint>& pts = trails_[e];
        if (tr.clear)
        {
            pts.clear(), tr.clear = false;
        }
        const auto* t = static_cast<const GamicTransform*>(world.get(e, kT));
        if (t)
        {
            const Vec3 p = t->position;
            if (pts.empty() || length(pts.back().pos - p) > std::max(0.001f, tr.min_distance))
            {
                pts.push_back({p, time});
            }
        }
        while (!pts.empty() && (pts.size() > 64 || time - pts.front().t > tr.lifetime))
        {
            pts.erase(pts.begin());
        }
        tr.points = static_cast<uint32_t>(pts.size());
    });
}

void Effects::render(World& world, Renderer& renderer, Vec3 camera_pos, Vec3 right, Vec3 up,
                     double time) const
{
    const GamicComponentId kEm = component_id<GamicParticleEmitter>();
    const GamicComponentId kTrail = component_id<GamicTrail>();
    std::vector<FxVertex> v;
    for (const auto& [e, pool] : pools_)
    {
        const auto* em = static_cast<const GamicParticleEmitter*>(world.get(e, kEm));
        if (!em || pool.particles.empty())
        {
            continue;
        }
        v.clear();
        for (const Particle& p : pool.particles)
        {
            const float s = p.size * 0.5f;
            const Vec3 r = right * s, u = up * s;
            const GamicColor c{p.color.r, p.color.g, p.color.b, p.color.a * std::max(0.0f, p.life)};
            const Vec3 q[4] = {p.pos - r + u, p.pos + r + u, p.pos + r - u, p.pos - r - u};
            const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
            for (int i = 0; i < 4; ++i)
            {
                v.push_back({q[i].x, q[i].y, q[i].z, uv[i][0], uv[i][1], c.r, c.g, c.b, c.a});
            }
        }
        renderer.draw_fx_quads(v.data(), static_cast<uint32_t>(v.size() / 4), em->texture.id,
                               em->additive ? BlendMode::Additive : BlendMode::Alpha);
    }
    for (const auto& [e, pts] : trails_)
    {
        const auto* tr = static_cast<const GamicTrail*>(world.get(e, kTrail));
        if (!tr || pts.size() < 2)
        {
            continue;
        }
        v.clear();
        auto side_at = [&](size_t k)
        {
            const Vec3 prev = pts[k ? k - 1 : 0].pos, next = pts[std::min(pts.size() - 1, k + 1)].pos;
            Vec3 tangent = next - prev;
            if (dot(tangent, tangent) < 1e-8f)
            {
                tangent = {0, 0, 1};
            }
            return normalize_or_zero(cross(tangent, camera_pos - pts[k].pos));
        };
        for (size_t k = 0; k + 1 < pts.size(); ++k)
        {
            const float age0 = static_cast<float>((time - pts[k].t) / std::max(0.01f, tr->lifetime));
            const float age1 = static_cast<float>((time - pts[k + 1].t) / std::max(0.01f, tr->lifetime));
            const float w0 = tr->width * std::pow(std::max(0.0f, 1 - age0), 0.7f);
            const float w1 = tr->width * std::pow(std::max(0.0f, 1 - age1), 0.7f);
            const float a0 = std::max(0.0f, 1 - age0) * tr->color.a,
                        a1 = std::max(0.0f, 1 - age1) * tr->color.a;
            const Vec3 s0 = side_at(k) * w0, s1 = side_at(k + 1) * w1;
            const Vec3 p0 = pts[k].pos, p1 = pts[k + 1].pos;
            const GamicColor c = tr->color;
            const float v0 = static_cast<float>(k) / static_cast<float>(pts.size() - 1);
            const float v1 = static_cast<float>(k + 1) / static_cast<float>(pts.size() - 1);
            const Vec3 q[4] = {p0 + s0, p1 + s1, p1 - s1, p0 - s0};
            const float uv[4][2] = {{0, v0}, {0, v1}, {1, v1}, {1, v0}};
            const float al[4] = {a0, a1, a1, a0};
            for (int i = 0; i < 4; ++i)
            {
                v.push_back({q[i].x, q[i].y, q[i].z, uv[i][0], uv[i][1], c.r, c.g, c.b, al[i]});
            }
        }
        renderer.draw_fx_quads(v.data(), static_cast<uint32_t>(v.size() / 4), tr->texture.id,
                               tr->additive ? BlendMode::Additive : BlendMode::Alpha);
    }
}

} // namespace gamic
