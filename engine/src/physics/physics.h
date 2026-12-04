// Jolt Physics behind a small interface. The ECS is the source of truth:
//   - RigidBody + Transform  -> Jolt body (created/recreated when shape params change)
//   - CharacterController + Transform -> Jolt CharacterVirtual
// Each step: ECS -> Jolt (create/remove/teleport/velocity edits), simulate, Jolt -> ECS.
// Single-threaded job system + JPH_CROSS_PLATFORM_DETERMINISTIC => deterministic runs.
#pragma once

#include "world/world.h"

#include <gamic/game_api.h>
#include <gamic/math.h>

#include <functional>
#include <memory>
#include <vector>

namespace gamic {

class PhysicsWorld
{
  public:
    PhysicsWorld();
    ~PhysicsWorld();
    PhysicsWorld(const PhysicsWorld&) = delete;
    PhysicsWorld& operator=(const PhysicsWorld&) = delete;

    void reset(); // remove every body/character (call when the world is cleared)
    void step(World& world, float dt);

    bool raycast(Vec3 origin, Vec3 direction, float max_distance, GamicRayHit* hit) const;
    const std::vector<GamicContact>& contacts() const;
    void apply_impulse(GamicEntity e, Vec3 impulse);
    size_t body_count() const;

    using LineFn = std::function<void(Vec3, Vec3, GamicColor)>;
    void debug_draw(World& world, const LineFn& line) const; // collider wireframes from components

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace gamic
