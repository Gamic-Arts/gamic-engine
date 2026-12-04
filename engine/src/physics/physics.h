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

    // Removes every body and character (call when the world is cleared).
    void reset();

    // Advances the simulation by dt seconds: sends the game's edits to Jolt (new, removed, teleported or
    // re-pushed bodies; changed shapes recreate the body), moves characters, simulates, and writes positions,
    // rotations and velocities back into the components.
    void step(World& world, float dt);

    // Casts a ray from origin along direction (need not be unit length) up to max_distance metres. True on a
    // hit, with the point, normal, distance and entity in *hit (hit may be null).
    bool raycast(Vec3 origin, Vec3 direction, float max_distance, GamicRayHit* hit) const;

    // The contacts that began during the last step.
    const std::vector<GamicContact>& contacts() const;

    // Adds an impulse (kg*m/s, world space) to the entity's body; does nothing if it has none yet.
    void apply_impulse(GamicEntity entity, Vec3 impulse);

    // How many bodies and characters exist.
    size_t body_count() const;

    using LineFn = std::function<void(Vec3, Vec3, GamicColor)>;
    // Calls line for each edge of every collider's wireframe (colored by kind: sensor, dynamic, kinematic,
    // static; characters by whether they stand on ground).
    void debug_draw(World& world, const LineFn& line) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace gamic
