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

namespace Layers {
constexpr JPH::ObjectLayer kNonMoving = 0;
constexpr JPH::ObjectLayer kMoving = 1;
} // namespace Layers

namespace BPLayers {
constexpr JPH::BroadPhaseLayer kNonMoving(0);
constexpr JPH::BroadPhaseLayer kMoving(1);
constexpr JPH::uint kCount = 2;
} // namespace BPLayers

class BPLayerInterface final : public JPH::BroadPhaseLayerInterface
{
  public:
    JPH::uint GetNumBroadPhaseLayers() const override { return BPLayers::kCount; }
    JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer layer) const override
    {
        return layer == Layers::kNonMoving ? BPLayers::kNonMoving : BPLayers::kMoving;
    }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer layer) const override
    {
        return layer == BPLayers::kNonMoving ? "NON_MOVING" : "MOVING";
    }
#endif
};

class ObjectVsBroadPhaseFilter final : public JPH::ObjectVsBroadPhaseLayerFilter
{
  public:
    bool ShouldCollide(JPH::ObjectLayer layer, JPH::BroadPhaseLayer bp) const override
    {
        return layer == Layers::kNonMoving ? bp == BPLayers::kMoving : true;
    }
};

class ObjectPairFilter final : public JPH::ObjectLayerPairFilter
{
  public:
    bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override
    {
        return !(a == Layers::kNonMoving && b == Layers::kNonMoving);
    }
};

class ContactCollector final : public JPH::ContactListener
{
  public:
    std::vector<GamicContact> pending;
    void OnContactAdded(const JPH::Body& b1, const JPH::Body& b2, const JPH::ContactManifold& m,
                        JPH::ContactSettings&) override
    {
        JPH::RVec3 p = m.GetWorldSpaceContactPointOn1(0);
        GamicContact c{};
        c.a = b1.GetUserData();
        c.b = b2.GetUserData();
        c.point = {static_cast<float>(p.GetX()), static_cast<float>(p.GetY()), static_cast<float>(p.GetZ())};
        c.normal = {m.mWorldSpaceNormal.GetX(), m.mWorldSpaceNormal.GetY(), m.mWorldSpaceNormal.GetZ()};
        pending.push_back(c);
    }
};

void jolt_trace(const char* fmt, ...)
{
    char buf[1024];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    GAMIC_DEBUG("jolt", "%s", buf);
}

#ifdef JPH_ENABLE_ASSERTS
bool jolt_assert(const char* expr, const char* msg, const char* file, JPH::uint line)
{
    GAMIC_ERROR("jolt", "assert %s:%u: %s %s", file, line, expr, msg ? msg : "");
    return false; // don't break into the debugger
}
#endif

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

JPH::Vec3 jv(Vec3 v)
{
    return {v.x, v.y, v.z};
}
JPH::Quat jq(Quat q)
{
    return JPH::Quat(q.x, q.y, q.z, q.w).Normalized();
}
Vec3 vv(JPH::Vec3 v)
{
    return {v.GetX(), v.GetY(), v.GetZ()};
}
Quat vq(JPH::Quat q)
{
    return {q.GetX(), q.GetY(), q.GetZ(), q.GetW()};
}

bool near(Vec3 a, Vec3 b, float eps = 1e-5f)
{
    return std::fabs(a.x - b.x) <= eps && std::fabs(a.y - b.y) <= eps && std::fabs(a.z - b.z) <= eps;
}
bool near(Quat a, Quat b, float eps = 1e-5f)
{
    float d = std::fabs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w);
    return d >= 1.0f - eps;
}

uint64_t hash_bytes(const void* p, size_t n, uint64_t h = 1469598103934665603ull)
{
    auto* b = static_cast<const uint8_t*>(p);
    for (size_t i = 0; i < n; ++i)
    {
        h = (h ^ b[i]) * 1099511628211ull;
    }
    return h;
}

uint64_t body_signature(const GamicRigidBody& rb)
{
    uint64_t h = hash_bytes(&rb.motion, sizeof(rb.motion));
    h = hash_bytes(&rb.shape, sizeof(rb.shape), h);
    h = hash_bytes(&rb.half_extents, sizeof(rb.half_extents), h);
    h = hash_bytes(&rb.radius, sizeof(rb.radius), h);
    h = hash_bytes(&rb.half_height, sizeof(rb.half_height), h);
    h = hash_bytes(&rb.mass, sizeof(rb.mass), h);
    h = hash_bytes(&rb.friction, sizeof(rb.friction), h);
    h = hash_bytes(&rb.restitution, sizeof(rb.restitution), h);
    return hash_bytes(&rb.is_sensor, sizeof(rb.is_sensor), h);
}

JPH::ShapeRefC make_shape(const GamicRigidBody& rb)
{
    switch (rb.shape)
    {
    case GAMIC_SHAPE_SPHERE:
        return new JPH::SphereShape(std::max(rb.radius, 0.01f));
    case GAMIC_SHAPE_CAPSULE:
        return new JPH::CapsuleShape(std::max(rb.half_height, 0.01f), std::max(rb.radius, 0.01f));
    default:
    {
        JPH::Vec3 he(std::max(rb.half_extents.x, 0.01f), std::max(rb.half_extents.y, 0.01f),
                     std::max(rb.half_extents.z, 0.01f));
        float convex = std::min(0.05f, he.ReduceMin() * 0.5f);
        return new JPH::BoxShape(he, convex);
    }
    }
}

} // namespace

struct PhysicsWorld::Impl
{
    JPH::TempAllocatorImpl temp{16 * 1024 * 1024};
    JPH::JobSystemSingleThreaded jobs{JPH::cMaxPhysicsJobs};
    BPLayerInterface bp_layers;
    ObjectVsBroadPhaseFilter ovb_filter;
    ObjectPairFilter pair_filter;
    ContactCollector listener;
    JPH::PhysicsSystem system;
    std::vector<GamicContact> contacts;

    struct BodyRec
    {
        JPH::BodyID id;
        uint64_t signature;
        Vec3 pos, lin, ang;
        Quat rot;
    };
    struct CharRec
    {
        JPH::Ref<JPH::CharacterVirtual> ch;
        uint64_t signature;
        Vec3 pos;
    };
    std::map<GamicEntity, BodyRec> bodies; // ordered => deterministic iteration
    std::map<GamicEntity, CharRec> chars;

    Impl()
    {
        system.Init(16384, 0, 16384, 8192, bp_layers, ovb_filter, pair_filter);
        system.SetContactListener(&listener);
        system.SetGravity(JPH::Vec3(0, -9.81f, 0));
    }

    void remove_body(std::map<GamicEntity, BodyRec>::iterator it)
    {
        JPH::BodyInterface& bi = system.GetBodyInterface();
        bi.RemoveBody(it->second.id);
        bi.DestroyBody(it->second.id);
        bodies.erase(it);
    }
};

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
    impl_->chars.clear();
    impl_->contacts.clear();
    impl_->listener.pending.clear();
}

size_t PhysicsWorld::body_count() const
{
    return impl_->bodies.size() + impl_->chars.size();
}
const std::vector<GamicContact>& PhysicsWorld::contacts() const
{
    return impl_->contacts;
}

void PhysicsWorld::apply_impulse(GamicEntity e, Vec3 impulse)
{
    auto it = impl_->bodies.find(e);
    if (it != impl_->bodies.end())
    {
        impl_->system.GetBodyInterface().AddImpulse(it->second.id, jv(impulse));
    }
}

void PhysicsWorld::step(World& world, float dt)
{
    Impl& I = *impl_;
    JPH::BodyInterface& bi = I.system.GetBodyInterface();
    const GamicComponentId kT = component_id<GamicTransform>();
    const GamicComponentId kRB = component_id<GamicRigidBody>();
    const GamicComponentId kCC = component_id<GamicCharacterController>();

    // ---- remove stale bodies/characters
    for (auto it = I.bodies.begin(); it != I.bodies.end();)
    {
        auto next = std::next(it);
        if (!world.get(it->first, kT) || !world.get(it->first, kRB))
        {
            I.remove_body(it);
        }
        it = next;
    }
    for (auto it = I.chars.begin(); it != I.chars.end();)
    {
        if (!world.get(it->first, kT) || !world.get(it->first, kCC))
        {
            it = I.chars.erase(it);
        }
        else
        {
            ++it;
        }
    }

    // ---- ECS -> Jolt: rigid bodies
    int created = 0;
    const GamicComponentId rb_ids[] = {kT, kRB};
    for (GamicEntity e : world.query(rb_ids, 2))
    {
        auto& t = *static_cast<GamicTransform*>(world.get(e, kT));
        auto& rb = *static_cast<GamicRigidBody*>(world.get(e, kRB));
        uint64_t sig = body_signature(rb);
        auto it = I.bodies.find(e);
        if (it != I.bodies.end() && it->second.signature != sig)
        {
            I.remove_body(it);
            it = I.bodies.end();
        }
        Vec3 pos = t.position, lin = rb.linear_velocity, ang = rb.angular_velocity;
        Quat rot = normalize(Quat(t.rotation));
        if (it == I.bodies.end())
        {
            auto motion = rb.motion == GAMIC_MOTION_DYNAMIC     ? JPH::EMotionType::Dynamic
                          : rb.motion == GAMIC_MOTION_KINEMATIC ? JPH::EMotionType::Kinematic
                                                                : JPH::EMotionType::Static;
            JPH::BodyCreationSettings s(make_shape(rb), JPH::RVec3(pos.x, pos.y, pos.z), jq(rot), motion,
                                        motion == JPH::EMotionType::Static ? Layers::kNonMoving
                                                                           : Layers::kMoving);
            s.mUserData = e;
            s.mFriction = rb.friction;
            s.mRestitution = rb.restitution;
            s.mIsSensor = rb.is_sensor;
            s.mCollideKinematicVsNonDynamic = rb.is_sensor;
            if (motion == JPH::EMotionType::Dynamic && rb.mass > 0)
            {
                s.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
                s.mMassPropertiesOverride.mMass = rb.mass;
            }
            if (motion != JPH::EMotionType::Static)
            {
                s.mLinearVelocity = jv(lin);
                s.mAngularVelocity = jv(ang);
            }
            JPH::BodyID id =
                bi.CreateAndAddBody(s, motion == JPH::EMotionType::Static ? JPH::EActivation::DontActivate
                                                                          : JPH::EActivation::Activate);
            if (id.IsInvalid())
            {
                GAMIC_ERROR("physics", "body creation failed for entity %s (limit reached?)",
                            world.name(e).c_str());
                continue;
            }
            I.bodies[e] = {id, sig, pos, lin, ang, rot};
            ++created;
            continue;
        }
        Impl::BodyRec& rec = it->second;
        if (!near(pos, rec.pos) || !near(rot, rec.rot))
        {
            if (rb.motion == GAMIC_MOTION_KINEMATIC)
            {
                bi.MoveKinematic(rec.id, JPH::RVec3(pos.x, pos.y, pos.z), jq(rot), dt);
            }
            else
            {
                bi.SetPositionAndRotation(rec.id, JPH::RVec3(pos.x, pos.y, pos.z), jq(rot),
                                          JPH::EActivation::Activate);
            }
        }
        if (rb.motion != GAMIC_MOTION_STATIC && (!near(lin, rec.lin) || !near(ang, rec.ang)))
        {
            bi.SetLinearAndAngularVelocity(rec.id, jv(lin), jv(ang));
        }
    }
    if (created > 16)
    {
        I.system.OptimizeBroadPhase();
    }

    // ---- characters
    const GamicComponentId cc_ids[] = {kT, kCC};
    const JPH::Vec3 gravity = I.system.GetGravity();
    for (GamicEntity e : world.query(cc_ids, 2))
    {
        auto& t = *static_cast<GamicTransform*>(world.get(e, kT));
        auto& cc = *static_cast<GamicCharacterController*>(world.get(e, kCC));
        uint64_t sig = hash_bytes(&cc.radius, sizeof(float) * 3);
        auto it = I.chars.find(e);
        if (it != I.chars.end() && it->second.signature != sig)
        {
            I.chars.erase(it);
            it = I.chars.end();
        }
        if (it == I.chars.end())
        {
            const float r = std::max(cc.radius, 0.05f), hh = std::max(cc.half_height, 0.01f);
            JPH::CharacterVirtualSettings settings;
            settings.mShape = new JPH::CapsuleShape(hh, r);
            settings.mInnerBodyShape = settings.mShape;
            settings.mInnerBodyLayer = Layers::kMoving;
            settings.mMaxSlopeAngle = deg_to_rad(cc.max_slope_deg);
            settings.mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisY(), hh); // contacts on the lower sphere
            Vec3 p = t.position;
            JPH::Ref<JPH::CharacterVirtual> ch = new JPH::CharacterVirtual(
                &settings, JPH::RVec3(p.x, p.y, p.z), JPH::Quat::sIdentity(), e, &I.system);
            it = I.chars.emplace(e, Impl::CharRec{ch, sig, p}).first;
        }
        Impl::CharRec& rec = it->second;
        Vec3 p = t.position;
        if (!near(p, rec.pos))
        {
            rec.ch->SetPosition(JPH::RVec3(p.x, p.y, p.z)); // teleport
        }

        Vec3 v = cc.velocity;
        const JPH::Vec3 g = gravity * cc.gravity_scale;
        bool grounded = rec.ch->GetGroundState() == JPH::CharacterVirtual::EGroundState::OnGround;
        if (grounded && v.y <= 0.0f)
        {
            v.y = 0.0f;
        }
        else
        {
            v += vv(g) * dt;
        }
        rec.ch->SetLinearVelocity(jv(v));

        JPH::CharacterVirtual::ExtendedUpdateSettings ups;
        rec.ch->ExtendedUpdate(dt, g, ups, I.system.GetDefaultBroadPhaseLayerFilter(Layers::kMoving),
                               I.system.GetDefaultLayerFilter(Layers::kMoving), {}, {}, I.temp);
        Vec3 np = vv(rec.ch->GetPosition());
        t.position = np;
        rec.pos = np;
        cc.velocity = vv(rec.ch->GetLinearVelocity());
        cc.on_ground = rec.ch->GetGroundState() == JPH::CharacterVirtual::EGroundState::OnGround;
    }

    // ---- simulate
    I.listener.pending.clear();
    I.system.Update(dt, 1, &I.temp, &I.jobs);
    I.contacts.swap(I.listener.pending);

    // ---- Jolt -> ECS
    for (auto& [e, rec] : I.bodies)
    {
        auto* t = static_cast<GamicTransform*>(world.get(e, kT));
        auto* rb = static_cast<GamicRigidBody*>(world.get(e, kRB));
        if (!t || !rb || rb->motion == GAMIC_MOTION_STATIC)
        {
            continue;
        }
        JPH::RVec3 p;
        JPH::Quat q;
        bi.GetPositionAndRotation(rec.id, p, q);
        t->position = vv(p);
        t->rotation = vq(q);
        rb->linear_velocity = vv(bi.GetLinearVelocity(rec.id));
        rb->angular_velocity = vv(bi.GetAngularVelocity(rec.id));
        rec.pos = t->position;
        rec.rot = t->rotation;
        rec.lin = rb->linear_velocity;
        rec.ang = rb->angular_velocity;
    }
}

bool PhysicsWorld::raycast(Vec3 origin, Vec3 direction, float max_distance, GamicRayHit* hit) const
{
    Vec3 d = normalize_or_zero(direction);
    if (dot(d, d) == 0 || max_distance <= 0)
    {
        return false;
    }
    JPH::RRayCast ray{JPH::RVec3(origin.x, origin.y, origin.z), jv(d * max_distance)};
    JPH::RayCastResult result;
    if (!impl_->system.GetNarrowPhaseQuery().CastRay(ray, result))
    {
        return false;
    }
    if (hit)
    {
        JPH::BodyLockRead lock(impl_->system.GetBodyLockInterface(), result.mBodyID);
        JPH::RVec3 p = ray.GetPointOnRay(result.mFraction);
        hit->point = vv(p);
        hit->distance = result.mFraction * max_distance;
        hit->entity = 0;
        hit->normal = {0, 1, 0};
        if (lock.Succeeded())
        {
            const JPH::Body& body = lock.GetBody();
            hit->entity = body.GetUserData();
            hit->normal = vv(body.GetWorldSpaceSurfaceNormal(result.mSubShapeID2, p));
        }
    }
    return true;
}

void PhysicsWorld::debug_draw(World& world, const LineFn& line) const
{
    auto box = [&](Vec3 c, Vec3 h, Quat r, GamicColor col)
    {
        Vec3 p[8];
        for (int i = 0; i < 8; ++i)
        {
            p[i] = c + rotate(r, Vec3{(i & 1) ? h.x : -h.x, (i & 2) ? h.y : -h.y, (i & 4) ? h.z : -h.z});
        }
        const int e[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3},
                              {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
        for (auto& k : e)
        {
            line(p[k[0]], p[k[1]], col);
        }
    };
    auto circle = [&](Vec3 c, Vec3 a, Vec3 b, float r, GamicColor col)
    {
        const int n = 20;
        for (int i = 0; i < n; ++i)
        {
            float t0 = static_cast<float>(i) / n * 2 * kPi, t1 = static_cast<float>(i + 1) / n * 2 * kPi;
            line(c + (a * std::cos(t0) + b * std::sin(t0)) * r, c + (a * std::cos(t1) + b * std::sin(t1)) * r,
                 col);
        }
    };
    auto capsule = [&](Vec3 c, Quat q, float hh, float r, GamicColor col)
    {
        Vec3 up = rotate(q, {0, 1, 0}), x = rotate(q, {1, 0, 0}), z = rotate(q, {0, 0, 1});
        for (float s : {-1.0f, 1.0f})
        {
            Vec3 cc = c + up * (hh * s);
            circle(cc, x, z, r, col);
            circle(cc, x, up, r, col);
            circle(cc, z, up, r, col);
        }
        for (Vec3 o : {x, x * -1.0f, z, z * -1.0f})
        {
            line(c + up * hh + o * r, c - up * hh + o * r, col);
        }
    };
    const GamicComponentId kT = component_id<GamicTransform>(), kRB = component_id<GamicRigidBody>(),
                           kCC = component_id<GamicCharacterController>();
    const GamicComponentId rb_ids[] = {kT, kRB};
    for (GamicEntity e : world.query(rb_ids, 2))
    {
        auto& t = *static_cast<GamicTransform*>(world.get(e, kT));
        auto& rb = *static_cast<GamicRigidBody*>(world.get(e, kRB));
        GamicColor col = rb.is_sensor                          ? rgba(1, 0.9f, 0.2f)
                         : rb.motion == GAMIC_MOTION_DYNAMIC   ? rgba(0.3f, 1, 0.4f)
                         : rb.motion == GAMIC_MOTION_KINEMATIC ? rgba(0.3f, 0.6f, 1)
                                                               : rgba(0.6f, 0.6f, 0.6f);
        Quat q = normalize(Quat(t.rotation));
        if (rb.shape == GAMIC_SHAPE_SPHERE)
        {
            circle(t.position, rotate(q, {1, 0, 0}), rotate(q, {0, 1, 0}), rb.radius, col);
            circle(t.position, rotate(q, {1, 0, 0}), rotate(q, {0, 0, 1}), rb.radius, col);
            circle(t.position, rotate(q, {0, 1, 0}), rotate(q, {0, 0, 1}), rb.radius, col);
        }
        else if (rb.shape == GAMIC_SHAPE_CAPSULE)
        {
            capsule(t.position, q, rb.half_height, rb.radius, col);
        }
        else
        {
            box(t.position, rb.half_extents, q, col);
        }
    }
    const GamicComponentId cc_ids[] = {kT, kCC};
    for (GamicEntity e : world.query(cc_ids, 2))
    {
        auto& t = *static_cast<GamicTransform*>(world.get(e, kT));
        auto& cc = *static_cast<GamicCharacterController*>(world.get(e, kCC));
        capsule(t.position, Quat{}, cc.half_height, cc.radius,
                cc.on_ground ? rgba(0.2f, 1, 1) : rgba(1, 0.4f, 1));
    }
}

} // namespace gamic
