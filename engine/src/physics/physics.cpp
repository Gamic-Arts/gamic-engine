// The Jolt Physics side of the engine: bodies and characters kept in step with the ECS (see physics.h).
#include "physics/physics.h"

#include "core/log.h"

#include <gamic/game.h>

// Jolt must be included first.
#include <Jolt/Jolt.h>

#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/RegisterTypes.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <map>

namespace gamic {
namespace {

constexpr float kMinSize = 0.01f;            // shapes smaller than this (m) are clamped up to it
constexpr float kMinCharacterRadius = 0.05f; // m
constexpr int kOptimizeAfterCreating = 16;   // bodies created in one step before the broad phase is rebuilt
constexpr float kNearEnough = 1e-5f;         // ECS edits smaller than this are not sent to Jolt
constexpr size_t kTempAllocatorBytes = 16 * 1024 * 1024;
constexpr JPH::uint kMaxBodies = 16384;
constexpr JPH::uint kMaxBodyPairs = 16384;
constexpr JPH::uint kMaxContactConstraints = 8192;

// Static bodies never collide with each other, so they live in their own layer.
namespace object_layers {
constexpr JPH::ObjectLayer kNonMoving = 0;
constexpr JPH::ObjectLayer kMoving = 1;
} // namespace object_layers

namespace broad_phase_layers {
constexpr JPH::BroadPhaseLayer kNonMoving(0);
constexpr JPH::BroadPhaseLayer kMoving(1);
constexpr JPH::uint kCount = 2;
} // namespace broad_phase_layers

class BroadPhaseLayerMap final : public JPH::BroadPhaseLayerInterface
{
public:
    JPH::uint GetNumBroadPhaseLayers() const override { return broad_phase_layers::kCount; }
    JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer layer) const override
    {
        return layer == object_layers::kNonMoving ? broad_phase_layers::kNonMoving
                                                  : broad_phase_layers::kMoving;
    }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer layer) const override
    {
        return layer == broad_phase_layers::kNonMoving ? "NON_MOVING" : "MOVING";
    }
#endif
};

class ObjectVsBroadPhaseFilter final : public JPH::ObjectVsBroadPhaseLayerFilter
{
public:
    bool ShouldCollide(JPH::ObjectLayer layer, JPH::BroadPhaseLayer broad_phase_layer) const override
    {
        return layer != object_layers::kNonMoving || broad_phase_layer == broad_phase_layers::kMoving;
    }
};

class ObjectPairFilter final : public JPH::ObjectLayerPairFilter
{
public:
    bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override
    {
        return !(a == object_layers::kNonMoving && b == object_layers::kNonMoving);
    }
};

// Collects the contacts Jolt reports during an update (the game reads them through contacts()).
class ContactCollector final : public JPH::ContactListener
{
public:
    std::vector<GamicContact> pending;
    void OnContactAdded(const JPH::Body& first, const JPH::Body& second, const JPH::ContactManifold& manifold,
                        JPH::ContactSettings&) override
    {
        const JPH::RVec3 point = manifold.GetWorldSpaceContactPointOn1(0);
        GamicContact contact{};
        contact.a = first.GetUserData();
        contact.b = second.GetUserData();
        contact.point = {static_cast<float>(point.GetX()), static_cast<float>(point.GetY()),
                         static_cast<float>(point.GetZ())};
        contact.normal = {manifold.mWorldSpaceNormal.GetX(), manifold.mWorldSpaceNormal.GetY(),
                          manifold.mWorldSpaceNormal.GetZ()};
        pending.push_back(contact);
    }
};

void jolt_trace(const char* format, ...)
{
    char message[1024];
    va_list args;
    va_start(args, format);
    std::vsnprintf(message, sizeof(message), format, args);
    va_end(args);
    GAMIC_DEBUG("jolt", "%s", message);
}

#ifdef JPH_ENABLE_ASSERTS
bool jolt_assert(const char* expression, const char* message, const char* file, JPH::uint line)
{
    GAMIC_ERROR("jolt", "assert %s:%u: %s %s", file, line, expression, message ? message : "");
    return false; // don't break into the debugger
}
#endif

// Jolt's process-wide setup (allocator, factory, type registry), done once.
void ensure_jolt_globals()
{
    static bool done = false;
    if (done)
    {
        return;
    }
    done = true;
    JPH::RegisterDefaultAllocator();
    JPH::Trace = jolt_trace;
    JPH_IF_ENABLE_ASSERTS(JPH::AssertFailed = jolt_assert;)
    JPH::Factory::sInstance = new JPH::Factory();
    JPH::RegisterTypes();
}

JPH::Vec3 to_jolt(Vec3 vector)
{
    return {vector.x, vector.y, vector.z};
}
JPH::RVec3 to_jolt_position(Vec3 position)
{
    return {position.x, position.y, position.z};
}
JPH::Quat to_jolt(Quat rotation)
{
    return JPH::Quat(rotation.x, rotation.y, rotation.z, rotation.w).Normalized();
}
Vec3 from_jolt(JPH::Vec3 vector)
{
    return {vector.GetX(), vector.GetY(), vector.GetZ()};
}
Quat from_jolt(JPH::Quat rotation)
{
    return {rotation.GetX(), rotation.GetY(), rotation.GetZ(), rotation.GetW()};
}

bool near(Vec3 a, Vec3 b)
{
    return std::fabs(a.x - b.x) <= kNearEnough && std::fabs(a.y - b.y) <= kNearEnough &&
           std::fabs(a.z - b.z) <= kNearEnough;
}
bool near(Quat a, Quat b)
{
    // q and -q are the same rotation: compare the absolute dot product
    const float alignment = std::fabs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w);
    return alignment >= 1.0f - kNearEnough;
}

// FNV-1a over bytes, continuing from hash.
uint64_t hash_bytes(const void* data, size_t size, uint64_t hash = 1469598103934665603ull)
{
    const auto* bytes = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < size; ++i)
    {
        hash = (hash ^ bytes[i]) * 1099511628211ull;
    }
    return hash;
}

// A hash of the fields Jolt can't change on a live body: when it changes, the body is created again.
uint64_t body_signature(const GamicRigidBody& body)
{
    uint64_t hash = hash_bytes(&body.motion, sizeof(body.motion));
    hash = hash_bytes(&body.shape, sizeof(body.shape), hash);
    hash = hash_bytes(&body.half_extents, sizeof(body.half_extents), hash);
    hash = hash_bytes(&body.radius, sizeof(body.radius), hash);
    hash = hash_bytes(&body.half_height, sizeof(body.half_height), hash);
    hash = hash_bytes(&body.mass, sizeof(body.mass), hash);
    hash = hash_bytes(&body.friction, sizeof(body.friction), hash);
    hash = hash_bytes(&body.restitution, sizeof(body.restitution), hash);
    return hash_bytes(&body.is_sensor, sizeof(body.is_sensor), hash);
}

// The same for a character: its radius, half height and slope limit (three floats in a row).
uint64_t character_signature(const GamicCharacterController& controller)
{
    return hash_bytes(&controller.radius, sizeof(float) * 3);
}

JPH::ShapeRefC make_shape(const GamicRigidBody& body)
{
    switch (body.shape)
    {
    case GAMIC_SHAPE_SPHERE:
        return new JPH::SphereShape(std::max(body.radius, kMinSize));
    case GAMIC_SHAPE_CAPSULE:
        return new JPH::CapsuleShape(std::max(body.half_height, kMinSize), std::max(body.radius, kMinSize));
    default:
    {
        const JPH::Vec3 half_extents(std::max(body.half_extents.x, kMinSize),
                                     std::max(body.half_extents.y, kMinSize),
                                     std::max(body.half_extents.z, kMinSize));
        const float convex_radius = std::min(0.05f, half_extents.ReduceMin() * 0.5f);
        return new JPH::BoxShape(half_extents, convex_radius);
    }
    }
}

JPH::EMotionType motion_type(const GamicRigidBody& body)
{
    if (body.motion == GAMIC_MOTION_DYNAMIC)
    {
        return JPH::EMotionType::Dynamic;
    }
    return body.motion == GAMIC_MOTION_KINEMATIC ? JPH::EMotionType::Kinematic : JPH::EMotionType::Static;
}

} // namespace

struct PhysicsWorld::Impl
{
    JPH::TempAllocatorImpl temp{kTempAllocatorBytes};
    JPH::JobSystemSingleThreaded jobs{JPH::cMaxPhysicsJobs};
    BroadPhaseLayerMap broad_phase_layers;
    ObjectVsBroadPhaseFilter object_vs_broad_phase;
    ObjectPairFilter object_pairs;
    ContactCollector listener;
    JPH::PhysicsSystem system;
    std::vector<GamicContact> contacts;

    // What the ECS held when it was last synced with Jolt: edits since then are sent to Jolt.
    struct BodyRecord
    {
        JPH::BodyID id;
        uint64_t signature;
        Vec3 pos;
        Vec3 linear;
        Vec3 angular;
        Quat rot;
    };
    struct CharacterRecord
    {
        JPH::Ref<JPH::CharacterVirtual> character;
        uint64_t signature;
        Vec3 pos;
    };
    std::map<GamicEntity, BodyRecord> bodies; // ordered, so iteration (and the simulation) is deterministic
    std::map<GamicEntity, CharacterRecord> characters;
    GamicComponentId transform_id = component_id<GamicTransform>();
    GamicComponentId body_id = component_id<GamicRigidBody>();
    GamicComponentId controller_id = component_id<GamicCharacterController>();

    Impl()
    {
        system.Init(kMaxBodies, 0, kMaxBodyPairs, kMaxContactConstraints, broad_phase_layers,
                    object_vs_broad_phase, object_pairs);
        system.SetContactListener(&listener);
        system.SetGravity(JPH::Vec3(0, -9.81f, 0));
    }

    void remove_body(std::map<GamicEntity, BodyRecord>::iterator record)
    {
        JPH::BodyInterface& body_interface = system.GetBodyInterface();
        body_interface.RemoveBody(record->second.id);
        body_interface.DestroyBody(record->second.id);
        bodies.erase(record);
    }

    void remove_stale(World& world);
    bool create_body(World& world, GamicEntity entity, const GamicTransform& transform,
                     const GamicRigidBody& body);
    void sync_body(BodyRecord& record, const GamicTransform& transform, const GamicRigidBody& body, float dt);
    void sync_bodies(World& world, float dt);
    CharacterRecord& character_for(GamicEntity entity, const GamicTransform& transform,
                                   const GamicCharacterController& controller);
    void move_character(GamicEntity entity, GamicTransform& transform, GamicCharacterController& controller,
                        float dt);
    void read_back_bodies(World& world);
};

// Drops the bodies and characters whose entity lost its components (or was destroyed).
void PhysicsWorld::Impl::remove_stale(World& world)
{
    for (auto it = bodies.begin(); it != bodies.end();)
    {
        auto next = std::next(it);
        if (!world.get(it->first, transform_id) || !world.get(it->first, body_id))
        {
            remove_body(it);
        }
        it = next;
    }
    for (auto it = characters.begin(); it != characters.end();)
    {
        if (!world.get(it->first, transform_id) || !world.get(it->first, controller_id))
        {
            it = characters.erase(it);
        }
        else
        {
            ++it;
        }
    }
}

bool PhysicsWorld::Impl::create_body(World& world, GamicEntity entity, const GamicTransform& transform,
                                     const GamicRigidBody& body)
{
    const Vec3 pos = transform.position;
    const Quat rot = normalize(Quat(transform.rotation));
    const JPH::EMotionType motion = motion_type(body);
    const bool is_static = motion == JPH::EMotionType::Static;
    JPH::BodyCreationSettings settings(make_shape(body), to_jolt_position(pos), to_jolt(rot), motion,
                                       is_static ? object_layers::kNonMoving : object_layers::kMoving);
    settings.mUserData = entity;
    settings.mFriction = body.friction;
    settings.mRestitution = body.restitution;
    settings.mIsSensor = body.is_sensor;
    settings.mCollideKinematicVsNonDynamic = body.is_sensor;
    if (motion == JPH::EMotionType::Dynamic && body.mass > 0)
    {
        settings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
        settings.mMassPropertiesOverride.mMass = body.mass;
    }
    if (!is_static)
    {
        settings.mLinearVelocity = to_jolt(Vec3(body.linear_velocity));
        settings.mAngularVelocity = to_jolt(Vec3(body.angular_velocity));
    }
    const JPH::BodyID id = system.GetBodyInterface().CreateAndAddBody(
        settings, is_static ? JPH::EActivation::DontActivate : JPH::EActivation::Activate);
    if (id.IsInvalid())
    {
        GAMIC_ERROR("physics", "body creation failed for entity %s (limit reached?)",
                    world.name(entity).c_str());
        return false;
    }
    bodies[entity] = {id, body_signature(body), pos, body.linear_velocity, body.angular_velocity, rot};
    return true;
}

// Sends edits the game made to a live body (teleports, velocity changes) to Jolt.
void PhysicsWorld::Impl::sync_body(BodyRecord& record, const GamicTransform& transform,
                                   const GamicRigidBody& body, float dt)
{
    JPH::BodyInterface& body_interface = system.GetBodyInterface();
    const Vec3 pos = transform.position;
    const Quat rot = normalize(Quat(transform.rotation));
    if (!near(pos, record.pos) || !near(rot, record.rot))
    {
        if (body.motion == GAMIC_MOTION_KINEMATIC)
        {
            body_interface.MoveKinematic(record.id, to_jolt_position(pos), to_jolt(rot), dt);
        }
        else
        {
            body_interface.SetPositionAndRotation(record.id, to_jolt_position(pos), to_jolt(rot),
                                                  JPH::EActivation::Activate);
        }
    }
    const Vec3 linear = body.linear_velocity;
    const Vec3 angular = body.angular_velocity;
    if (body.motion != GAMIC_MOTION_STATIC &&
        (!near(linear, record.linear) || !near(angular, record.angular)))
    {
        body_interface.SetLinearAndAngularVelocity(record.id, to_jolt(linear), to_jolt(angular));
    }
}

void PhysicsWorld::Impl::sync_bodies(World& world, float dt)
{
    int created = 0;
    const GamicComponentId wanted[] = {transform_id, body_id};
    for (GamicEntity entity : world.query(wanted, 2))
    {
        const auto& transform = *static_cast<const GamicTransform*>(world.get(entity, transform_id));
        const auto& body = *static_cast<const GamicRigidBody*>(world.get(entity, body_id));
        auto record = bodies.find(entity);
        if (record != bodies.end() && record->second.signature != body_signature(body))
        {
            remove_body(record);
            record = bodies.end();
        }
        if (record == bodies.end())
        {
            created += create_body(world, entity, transform, body) ? 1 : 0;
            continue;
        }
        sync_body(record->second, transform, body, dt);
    }
    if (created > kOptimizeAfterCreating)
    {
        system.OptimizeBroadPhase();
    }
}

PhysicsWorld::Impl::CharacterRecord&
PhysicsWorld::Impl::character_for(GamicEntity entity, const GamicTransform& transform,
                                  const GamicCharacterController& controller)
{
    const uint64_t signature = character_signature(controller);
    auto record = characters.find(entity);
    if (record != characters.end() && record->second.signature != signature)
    {
        characters.erase(record);
        record = characters.end();
    }
    if (record != characters.end())
    {
        return record->second;
    }
    const float radius = std::max(controller.radius, kMinCharacterRadius);
    const float half_height = std::max(controller.half_height, kMinSize);
    JPH::CharacterVirtualSettings settings;
    settings.mShape = new JPH::CapsuleShape(half_height, radius);
    settings.mInnerBodyShape = settings.mShape;
    settings.mInnerBodyLayer = object_layers::kMoving;
    settings.mMaxSlopeAngle = deg_to_rad(controller.max_slope_deg);
    // only contacts on the capsule's lower sphere count as standing on something
    settings.mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisY(), half_height);
    const Vec3 pos = transform.position;
    JPH::Ref<JPH::CharacterVirtual> character =
        new JPH::CharacterVirtual(&settings, to_jolt_position(pos), JPH::Quat::sIdentity(), entity, &system);
    return characters.emplace(entity, CharacterRecord{character, signature, pos}).first->second;
}

void PhysicsWorld::Impl::move_character(GamicEntity entity, GamicTransform& transform,
                                        GamicCharacterController& controller, float dt)
{
    CharacterRecord& record = character_for(entity, transform, controller);
    JPH::CharacterVirtual& character = *record.character;
    const Vec3 pos = transform.position;
    if (!near(pos, record.pos))
    {
        character.SetPosition(to_jolt_position(pos)); // the game teleported it
    }

    Vec3 velocity = controller.velocity;
    const JPH::Vec3 gravity = system.GetGravity() * controller.gravity_scale;
    const bool grounded = character.GetGroundState() == JPH::CharacterVirtual::EGroundState::OnGround;
    if (grounded && velocity.y <= 0.0f)
    {
        velocity.y = 0.0f;
    }
    else
    {
        velocity += from_jolt(gravity) * dt;
    }
    character.SetLinearVelocity(to_jolt(velocity));

    JPH::CharacterVirtual::ExtendedUpdateSettings update_settings;
    character.ExtendedUpdate(dt, gravity, update_settings,
                             system.GetDefaultBroadPhaseLayerFilter(object_layers::kMoving),
                             system.GetDefaultLayerFilter(object_layers::kMoving), {}, {}, temp);
    const Vec3 moved_to = from_jolt(character.GetPosition());
    transform.position = moved_to;
    record.pos = moved_to;
    controller.velocity = from_jolt(character.GetLinearVelocity());
    controller.on_ground = character.GetGroundState() == JPH::CharacterVirtual::EGroundState::OnGround;
}

// Copies where the simulation moved each body back into its Transform and RigidBody.
void PhysicsWorld::Impl::read_back_bodies(World& world)
{
    JPH::BodyInterface& body_interface = system.GetBodyInterface();
    for (auto& [entity, record] : bodies)
    {
        auto* transform = static_cast<GamicTransform*>(world.get(entity, transform_id));
        auto* body = static_cast<GamicRigidBody*>(world.get(entity, body_id));
        if (!transform || !body || body->motion == GAMIC_MOTION_STATIC)
        {
            continue;
        }
        JPH::RVec3 pos;
        JPH::Quat rot;
        body_interface.GetPositionAndRotation(record.id, pos, rot);
        transform->position = from_jolt(pos);
        transform->rotation = from_jolt(rot);
        body->linear_velocity = from_jolt(body_interface.GetLinearVelocity(record.id));
        body->angular_velocity = from_jolt(body_interface.GetAngularVelocity(record.id));
        record.pos = transform->position;
        record.rot = transform->rotation;
        record.linear = body->linear_velocity;
        record.angular = body->angular_velocity;
    }
}

PhysicsWorld::PhysicsWorld()
{
    ensure_jolt_globals();
    impl_ = std::make_unique<Impl>();
}

PhysicsWorld::~PhysicsWorld()
{
    reset();
}

void PhysicsWorld::reset()
{
    if (!impl_)
    {
        return;
    }
    while (!impl_->bodies.empty())
    {
        impl_->remove_body(impl_->bodies.begin());
    }
    impl_->characters.clear();
    impl_->contacts.clear();
    impl_->listener.pending.clear();
}

size_t PhysicsWorld::body_count() const
{
    return impl_->bodies.size() + impl_->characters.size();
}

const std::vector<GamicContact>& PhysicsWorld::contacts() const
{
    return impl_->contacts;
}

void PhysicsWorld::apply_impulse(GamicEntity entity, Vec3 impulse)
{
    auto record = impl_->bodies.find(entity);
    if (record != impl_->bodies.end())
    {
        impl_->system.GetBodyInterface().AddImpulse(record->second.id, to_jolt(impulse));
    }
}

void PhysicsWorld::step(World& world, float dt)
{
    Impl& physics = *impl_;
    physics.remove_stale(world);
    physics.sync_bodies(world, dt);
    // characters move before the simulation step, against where the bodies are now
    const GamicComponentId wanted[] = {physics.transform_id, physics.controller_id};
    for (GamicEntity entity : world.query(wanted, 2))
    {
        auto& transform = *static_cast<GamicTransform*>(world.get(entity, physics.transform_id));
        auto& controller = *static_cast<GamicCharacterController*>(world.get(entity, physics.controller_id));
        physics.move_character(entity, transform, controller, dt);
    }
    physics.listener.pending.clear();
    physics.system.Update(dt, 1, &physics.temp, &physics.jobs);
    physics.contacts.swap(physics.listener.pending);
    physics.read_back_bodies(world);
}

bool PhysicsWorld::raycast(Vec3 origin, Vec3 direction, float max_distance, GamicRayHit* hit) const
{
    const Vec3 unit = normalize_or_zero(direction);
    if (dot(unit, unit) == 0 || max_distance <= 0)
    {
        return false;
    }
    const JPH::RRayCast ray{to_jolt_position(origin), to_jolt(unit * max_distance)};
    JPH::RayCastResult result;
    if (!impl_->system.GetNarrowPhaseQuery().CastRay(ray, result))
    {
        return false;
    }
    if (hit)
    {
        JPH::BodyLockRead lock(impl_->system.GetBodyLockInterface(), result.mBodyID);
        const JPH::RVec3 point = ray.GetPointOnRay(result.mFraction);
        hit->point = from_jolt(point);
        hit->distance = result.mFraction * max_distance;
        hit->entity = 0;
        hit->normal = {0, 1, 0};
        if (lock.Succeeded())
        {
            const JPH::Body& body = lock.GetBody();
            hit->entity = body.GetUserData();
            hit->normal = from_jolt(body.GetWorldSpaceSurfaceNormal(result.mSubShapeID2, point));
        }
    }
    return true;
}

namespace {

void draw_box(const PhysicsWorld::LineFn& line, Vec3 center, Vec3 half, Quat rotation, GamicColor color)
{
    Vec3 corners[8];
    for (int i = 0; i < 8; ++i)
    {
        const Vec3 offset{(i & 1) ? half.x : -half.x, (i & 2) ? half.y : -half.y, (i & 4) ? half.z : -half.z};
        corners[i] = center + rotate(rotation, offset);
    }
    const int edges[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3},
                              {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    for (const auto& edge : edges)
    {
        line(corners[edge[0]], corners[edge[1]], color);
    }
}

// A circle of radius around center in the plane spanned by the unit axes a and b.
void draw_circle(const PhysicsWorld::LineFn& line, Vec3 center, Vec3 a, Vec3 b, float radius,
                 GamicColor color)
{
    const int segments = 20;
    for (int i = 0; i < segments; ++i)
    {
        const float start = static_cast<float>(i) / segments * 2 * kPi;
        const float end = static_cast<float>(i + 1) / segments * 2 * kPi;
        line(center + (a * std::cos(start) + b * std::sin(start)) * radius,
             center + (a * std::cos(end) + b * std::sin(end)) * radius, color);
    }
}

void draw_capsule(const PhysicsWorld::LineFn& line, Vec3 center, Quat rotation, float half_height,
                  float radius, GamicColor color)
{
    const Vec3 up = rotate(rotation, {0, 1, 0});
    const Vec3 right = rotate(rotation, {1, 0, 0});
    const Vec3 forward = rotate(rotation, {0, 0, 1});
    for (float side : {-1.0f, 1.0f})
    {
        const Vec3 end = center + up * (half_height * side);
        draw_circle(line, end, right, forward, radius, color);
        draw_circle(line, end, right, up, radius, color);
        draw_circle(line, end, forward, up, radius, color);
    }
    for (Vec3 outward : {right, right * -1.0f, forward, forward * -1.0f})
    {
        line(center + up * half_height + outward * radius, center - up * half_height + outward * radius,
             color);
    }
}

GamicColor collider_color(const GamicRigidBody& body)
{
    if (body.is_sensor)
    {
        return rgba(1, 0.9f, 0.2f);
    }
    if (body.motion == GAMIC_MOTION_DYNAMIC)
    {
        return rgba(0.3f, 1, 0.4f);
    }
    return body.motion == GAMIC_MOTION_KINEMATIC ? rgba(0.3f, 0.6f, 1) : rgba(0.6f, 0.6f, 0.6f);
}

} // namespace

void PhysicsWorld::debug_draw(World& world, const LineFn& line) const
{
    const GamicComponentId transform_id = impl_->transform_id;
    const GamicComponentId body_id = impl_->body_id;
    const GamicComponentId controller_id = impl_->controller_id;
    const GamicComponentId with_body[] = {transform_id, body_id};
    for (GamicEntity entity : world.query(with_body, 2))
    {
        const auto& transform = *static_cast<const GamicTransform*>(world.get(entity, transform_id));
        const auto& body = *static_cast<const GamicRigidBody*>(world.get(entity, body_id));
        const GamicColor color = collider_color(body);
        const Quat rotation = normalize(Quat(transform.rotation));
        const Vec3 center = transform.position;
        if (body.shape == GAMIC_SHAPE_SPHERE)
        {
            const Vec3 x = rotate(rotation, {1, 0, 0});
            const Vec3 y = rotate(rotation, {0, 1, 0});
            const Vec3 z = rotate(rotation, {0, 0, 1});
            draw_circle(line, center, x, y, body.radius, color);
            draw_circle(line, center, x, z, body.radius, color);
            draw_circle(line, center, y, z, body.radius, color);
        }
        else if (body.shape == GAMIC_SHAPE_CAPSULE)
        {
            draw_capsule(line, center, rotation, body.half_height, body.radius, color);
        }
        else
        {
            draw_box(line, center, body.half_extents, rotation, color);
        }
    }
    const GamicComponentId with_controller[] = {transform_id, controller_id};
    for (GamicEntity entity : world.query(with_controller, 2))
    {
        const auto& transform = *static_cast<const GamicTransform*>(world.get(entity, transform_id));
        const auto& controller =
            *static_cast<const GamicCharacterController*>(world.get(entity, controller_id));
        draw_capsule(line, transform.position, Quat{}, controller.half_height, controller.radius,
                     controller.on_ground ? rgba(0.2f, 1, 1) : rgba(1, 0.4f, 1));
    }
}

} // namespace gamic
