// game.h — header-only C++ layer over game_api.h: reflection macros, typed ECS helpers, RNG,
// logging. Shared by engine and game; nothing here crosses the ABI except plain C data.
#pragma once

#include <gamic/game_api.h>
#include <gamic/math.h>

#include <algorithm>
#include <initializer_list>

#include <algorithm>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <vector>

namespace gamic {

// ---- Hashing / ids ----------------------------------------------------------------------------
constexpr uint32_t fnv1a(const char* s)
{
    uint32_t h = 2166136261u;
    while (*s)
    {
        h ^= static_cast<uint8_t>(*s++);
        h *= 16777619u;
    }
    return h;
}
constexpr GamicActionId action_id(const char* name)
{
    return fnv1a(name);
}

constexpr GamicColor rgba(float r, float g, float b, float a = 1.0f)
{
    return {r, g, b, a};
}
constexpr GamicColor kWhite = rgba(1, 1, 1);

// Entity handle with its own type, so reflection knows a field holds an entity (no GAMIC_F_ENTITY
// needed). Same layout as GamicEntity and converts to/from it freely; 0 / default = no entity.
struct Entity
{
    GamicEntity id = 0;
    constexpr Entity() = default;
    constexpr Entity(GamicEntity raw) : id(raw) {}        // NOLINT(google-explicit-constructor)
    constexpr operator GamicEntity() const { return id; } // NOLINT(google-explicit-constructor)
};
static_assert(sizeof(Entity) == sizeof(GamicEntity));

// ---- Reflection -------------------------------------------------------------------------------
namespace detail {
template <class T> struct FieldTraits; // unsupported field type: use GAMIC_F_BYTES or a supported type
#define GAMIC_DETAIL_TRAIT(CType, Enum)                                                                      \
    template <> struct FieldTraits<CType>                                                                    \
    {                                                                                                        \
        static constexpr GamicFieldType type = Enum;                                                         \
        static constexpr uint32_t count = 1;                                                                 \
    };
GAMIC_DETAIL_TRAIT(float, GAMIC_FIELD_F32)
GAMIC_DETAIL_TRAIT(int32_t, GAMIC_FIELD_I32)
GAMIC_DETAIL_TRAIT(uint32_t, GAMIC_FIELD_U32)
GAMIC_DETAIL_TRAIT(uint64_t, GAMIC_FIELD_U64)
GAMIC_DETAIL_TRAIT(bool, GAMIC_FIELD_BOOL)
GAMIC_DETAIL_TRAIT(GamicVec2, GAMIC_FIELD_VEC2)
GAMIC_DETAIL_TRAIT(Vec2, GAMIC_FIELD_VEC2)
GAMIC_DETAIL_TRAIT(GamicVec3, GAMIC_FIELD_VEC3)
GAMIC_DETAIL_TRAIT(Vec3, GAMIC_FIELD_VEC3)
GAMIC_DETAIL_TRAIT(GamicQuat, GAMIC_FIELD_QUAT)
GAMIC_DETAIL_TRAIT(Quat, GAMIC_FIELD_QUAT)
GAMIC_DETAIL_TRAIT(GamicColor, GAMIC_FIELD_COLOR)
GAMIC_DETAIL_TRAIT(GamicMesh, GAMIC_FIELD_MESH)
GAMIC_DETAIL_TRAIT(GamicTexture, GAMIC_FIELD_TEXTURE)
GAMIC_DETAIL_TRAIT(GamicSound, GAMIC_FIELD_SOUND)
GAMIC_DETAIL_TRAIT(GamicMaterial, GAMIC_FIELD_MATERIAL)
GAMIC_DETAIL_TRAIT(Entity, GAMIC_FIELD_ENTITY)
#undef GAMIC_DETAIL_TRAIT
template <class T, size_t N> struct FieldTraits<T[N]>
{
    static constexpr GamicFieldType type = FieldTraits<T>::type;
    static constexpr uint32_t count = static_cast<uint32_t>(N);
};
template <size_t N> struct FieldTraits<char[N]>
{
    static constexpr GamicFieldType type = GAMIC_FIELD_STRING;
    static constexpr uint32_t count = 1;
};

template <class F>
constexpr GamicFieldDesc make_field(const char* name, size_t offset, const char* enums = nullptr)
{
    return {name,
            FieldTraits<F>::type,
            static_cast<uint32_t>(offset),
            static_cast<uint32_t>(sizeof(F)),
            FieldTraits<F>::count,
            enums};
}
template <class F>
constexpr GamicFieldDesc make_field_as(const char* name, size_t offset, GamicFieldType type)
{
    return {name, type, static_cast<uint32_t>(offset), static_cast<uint32_t>(sizeof(F)), 1, nullptr};
}
} // namespace detail

// Field descriptors. T is the struct, f the member.
#define GAMIC_F(T, f) ::gamic::detail::make_field<decltype(T::f)>(#f, offsetof(T, f))
// Enum stored as i32/u32; dumps, scenes, the inspector and UI bindings use the names ("menu|play").
#define GAMIC_F_ENUM(T, f, names) ::gamic::detail::make_field<decltype(T::f)>(#f, offsetof(T, f), names)
#define GAMIC_F_ENTITY(T, f)                                                                                 \
    ::gamic::detail::make_field_as<decltype(T::f)>(#f, offsetof(T, f), GAMIC_FIELD_ENTITY)
#define GAMIC_F_BYTES(T, f)                                                                                  \
    ::gamic::detail::make_field_as<decltype(T::f)>(#f, offsetof(T, f), GAMIC_FIELD_BYTES)

// Declare reflection for a struct. Use in the same namespace as T (found by ADL):
//   struct Health { float current = 100; float max = 100; };
//   GAMIC_REFLECT(Health, GAMIC_F(Health, current), GAMIC_F(Health, max))
// Defaults come from T's default member initializers.
#define GAMIC_REFLECT(T, ...) GAMIC_REFLECT_EX(T, #T, T{}, __VA_ARGS__)
#define GAMIC_REFLECT_EX(T, NAME, DEFAULTS, ...)                                                             \
    [[maybe_unused]] inline const GamicTypeDesc& gamic_reflect(T*)                                           \
    {                                                                                                        \
        static const T kDefaults = DEFAULTS;                                                                 \
        static const GamicFieldDesc kFields[] = {__VA_ARGS__};                                               \
        static const GamicTypeDesc kDesc = {NAME,                                                            \
                                            static_cast<uint32_t>(sizeof(T)),                                \
                                            static_cast<uint32_t>(alignof(T)),                               \
                                            kFields,                                                         \
                                            static_cast<uint32_t>(sizeof(kFields) / sizeof(kFields[0])),     \
                                            &kDefaults};                                                     \
        return kDesc;                                                                                        \
    }

// Shorter form: list the field names once. Field kinds come from their C++ types (Entity => entity,
// Rng => opaque bytes). Enum fields still need GAMIC_REFLECT + GAMIC_F_ENUM.
//   struct Walker { float move_speed = 4; float jump_speed = 7; };
//   GAMIC_COMPONENT(Walker, move_speed, jump_speed)
#define GAMIC_COMPONENT(T, ...) GAMIC_REFLECT(T, GAMIC_DETAIL_FOR_EACH(GAMIC_F, T, __VA_ARGS__))
#define GAMIC_STATE(T, ...) GAMIC_COMPONENT(T, __VA_ARGS__) // same thing, for the game's state struct

// GAMIC_DETAIL_FOR_EACH(m, T, a, b, c) => m(T, a), m(T, b), m(T, c)   (up to 256 items)
#define GAMIC_DETAIL_PARENS ()
#define GAMIC_DETAIL_EXPAND(...)                                                                             \
    GAMIC_DETAIL_EXPAND3(GAMIC_DETAIL_EXPAND3(GAMIC_DETAIL_EXPAND3(GAMIC_DETAIL_EXPAND3(__VA_ARGS__))))
#define GAMIC_DETAIL_EXPAND3(...)                                                                            \
    GAMIC_DETAIL_EXPAND2(GAMIC_DETAIL_EXPAND2(GAMIC_DETAIL_EXPAND2(GAMIC_DETAIL_EXPAND2(__VA_ARGS__))))
#define GAMIC_DETAIL_EXPAND2(...)                                                                            \
    GAMIC_DETAIL_EXPAND1(GAMIC_DETAIL_EXPAND1(GAMIC_DETAIL_EXPAND1(GAMIC_DETAIL_EXPAND1(__VA_ARGS__))))
#define GAMIC_DETAIL_EXPAND1(...)                                                                            \
    GAMIC_DETAIL_EXPAND0(GAMIC_DETAIL_EXPAND0(GAMIC_DETAIL_EXPAND0(GAMIC_DETAIL_EXPAND0(__VA_ARGS__))))
#define GAMIC_DETAIL_EXPAND0(...) __VA_ARGS__
#define GAMIC_DETAIL_FOR_EACH(m, T, ...)                                                                     \
    __VA_OPT__(GAMIC_DETAIL_EXPAND(GAMIC_DETAIL_FOR_EACH_1(m, T, __VA_ARGS__)))
#define GAMIC_DETAIL_FOR_EACH_1(m, T, a, ...)                                                                \
    m(T, a) __VA_OPT__(, GAMIC_DETAIL_FOR_EACH_AGAIN GAMIC_DETAIL_PARENS(m, T, __VA_ARGS__))
#define GAMIC_DETAIL_FOR_EACH_AGAIN() GAMIC_DETAIL_FOR_EACH_1

template <class T> const GamicTypeDesc& type_desc()
{
    return gamic_reflect(static_cast<T*>(nullptr));
}
template <class T> GamicComponentId component_id()
{
    static const GamicComponentId id = fnv1a(type_desc<T>().name);
    return id;
}

// ---- Deterministic RNG (PCG32). Trivially copyable: store it in game state (GAMIC_F_BYTES). --------
struct Rng
{
    uint64_t state = 0x853c49e6748fea9bULL;
    uint64_t inc = 0xda3e39cb94b95bdbULL;

    void seed(uint64_t seed_value, uint64_t stream = 54u)
    {
        state = 0;
        inc = (stream << 1u) | 1u;
        next_u32();
        state += seed_value;
        next_u32();
    }
    uint32_t next_u32()
    {
        uint64_t old = state;
        state = old * 6364136223846793005ULL + inc;
        auto xorshifted = static_cast<uint32_t>(((old >> 18u) ^ old) >> 27u);
        auto rot = static_cast<uint32_t>(old >> 59u);
        return (xorshifted >> rot) | (xorshifted << ((~rot + 1u) & 31u));
    }
    float next_float() { return static_cast<float>(next_u32() >> 8) * (1.0f / 16777216.0f); } // [0,1)
    float range(float lo, float hi) { return lo + (hi - lo) * next_float(); }
};

namespace detail {
template <> struct FieldTraits<Rng>
{
    static constexpr GamicFieldType type = GAMIC_FIELD_BYTES;
    static constexpr uint32_t count = 1;
};
} // namespace detail

// ---- Logging ----------------------------------------------------------------------------------
#if defined(__clang__) || defined(__GNUC__)
__attribute__((format(printf, 3, 4)))
#endif
inline void logf(const GamicEngineAPI* api, GamicLogLevel level, const char* fmt, ...)
{
    char buf[1024];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    api->log(level, buf);
}

// ---- Typed ECS access -------------------------------------------------------------------------
// Thin, stateless wrapper: construct one per call (`gamic::Ecs ecs{api};`). Never store in state.
struct Ecs
{
    const GamicEngineAPI* api;

    GamicEntity create(const char* name = nullptr) const { return api->create_entity(name); }
    void destroy(GamicEntity e) const { api->destroy_entity(e); }
    bool alive(GamicEntity e) const { return api->is_alive(e); }
    GamicEntity find(const char* name) const { return api->find_entity(name); }

    template <class T> T* get(GamicEntity e) const
    {
        return static_cast<T*>(api->get_component(e, component_id<T>()));
    }
    template <class T> T* add(GamicEntity e) const
    {
        return static_cast<T*>(api->add_component(e, component_id<T>()));
    }
    template <class T> bool remove(GamicEntity e) const
    {
        return api->remove_component(e, component_id<T>());
    }
    template <class T> bool has(GamicEntity e) const { return get<T>(e) != nullptr; }

    template <class... Ts> std::vector<GamicEntity> query() const
    {
        const GamicComponentId ids[] = {component_id<Ts>()...};
        std::vector<GamicEntity> out(64);
        uint32_t n = api->query(ids, sizeof...(Ts), out.data(), static_cast<uint32_t>(out.size()));
        if (n > out.size())
        {
            out.resize(n);
            n = api->query(ids, sizeof...(Ts), out.data(), static_cast<uint32_t>(out.size()));
        }
        out.resize(n);
        return out;
    }
    // f(entity, T1&, T2&, ...). Components are re-fetched per entity, so f may add/remove/destroy.
    template <class... Ts, class F> void each(F&& f) const
    {
        for (GamicEntity e : query<Ts...>())
        {
            if (!((get<Ts>(e) != nullptr) && ...))
            {
                continue;
            }
            f(e, *get<Ts>(e)...);
        }
    }
};

inline void debug_box(const GamicEngineAPI* api, Vec3 center, Vec3 half, Quat rot, GamicColor color)
{
    Vec3 c[8];
    for (int i = 0; i < 8; ++i)
    {
        c[i] = center + rotate(rot, Vec3{(i & 1) ? half.x : -half.x, (i & 2) ? half.y : -half.y,
                                         (i & 4) ? half.z : -half.z});
    }
    const int edges[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3},
                              {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    for (auto& e : edges)
    {
        api->debug_line(c[e[0]], c[e[1]], color);
    }
}
inline void debug_circle(const GamicEngineAPI* api, Vec3 center, Vec3 axis_a, Vec3 axis_b, float r,
                         GamicColor color)
{
    const int n = 24;
    for (int i = 0; i < n; ++i)
    {
        float a0 = static_cast<float>(i) / n * 2 * kPi;
        float a1 = static_cast<float>(i + 1) / n * 2 * kPi;
        api->debug_line(center + (axis_a * std::cos(a0) + axis_b * std::sin(a0)) * r,
                        center + (axis_a * std::cos(a1) + axis_b * std::sin(a1)) * r, color);
    }
}
inline void debug_sphere(const GamicEngineAPI* api, Vec3 center, float r, GamicColor color)
{
    debug_circle(api, center, {1, 0, 0}, {0, 1, 0}, r, color);
    debug_circle(api, center, {1, 0, 0}, {0, 0, 1}, r, color);
    debug_circle(api, center, {0, 1, 0}, {0, 0, 1}, r, color);
}

} // namespace gamic

// ---- Reflection for built-in components (global namespace, ADL on the C structs) --------------
GAMIC_REFLECT_EX(GamicTransform, "Transform", (GamicTransform{{0, 0, 0}, {0, 0, 0, 1}, {1, 1, 1}}),
                 GAMIC_F(GamicTransform, position), GAMIC_F(GamicTransform, rotation),
                 GAMIC_F(GamicTransform, scale))

GAMIC_REFLECT_EX(GamicSprite, "Sprite", (GamicSprite{{0}, {1, 1}, {1, 1, 1, 1}, {0, 0}, {0, 0}, 0}),
                 GAMIC_F(GamicSprite, texture), GAMIC_F(GamicSprite, size), GAMIC_F(GamicSprite, color),
                 GAMIC_F(GamicSprite, uv_min), GAMIC_F(GamicSprite, uv_max), GAMIC_F(GamicSprite, order))

GAMIC_REFLECT_EX(GamicSpriteAnimator, "SpriteAnimator",
                 (GamicSpriteAnimator{{16, 16}, {0, 0}, {0, 0}, 1, {0}, 1, 8.0f, true, true, 0.0f, 0}),
                 GAMIC_F(GamicSpriteAnimator, cell), GAMIC_F(GamicSpriteAnimator, origin),
                 GAMIC_F(GamicSpriteAnimator, stride), GAMIC_F(GamicSpriteAnimator, columns),
                 GAMIC_F(GamicSpriteAnimator, frames), GAMIC_F(GamicSpriteAnimator, count),
                 GAMIC_F(GamicSpriteAnimator, fps), GAMIC_F(GamicSpriteAnimator, loop),
                 GAMIC_F(GamicSpriteAnimator, playing), GAMIC_F(GamicSpriteAnimator, time),
                 GAMIC_F(GamicSpriteAnimator, frame))

GAMIC_REFLECT_EX(GamicMeshRenderer, "MeshRenderer",
                 (GamicMeshRenderer{{0}, {0}, {1, 1, 1, 1}, 0.0f, true, true, {0}, 0, {}, {}}),
                 GAMIC_F(GamicMeshRenderer, mesh), GAMIC_F(GamicMeshRenderer, texture),
                 GAMIC_F(GamicMeshRenderer, color), GAMIC_F(GamicMeshRenderer, emissive),
                 GAMIC_F(GamicMeshRenderer, cast_shadows), GAMIC_F(GamicMeshRenderer, visible),
                 GAMIC_F(GamicMeshRenderer, material), GAMIC_F(GamicMeshRenderer, order),
                 GAMIC_F(GamicMeshRenderer, params), GAMIC_F(GamicMeshRenderer, morph))

GAMIC_REFLECT_EX(
    GamicParticleEmitter, "ParticleEmitter",
    (GamicParticleEmitter{
        {0}, {1, 1, 1, 1}, 0.0f, true, 0, 1.0f, 2.0f, {0, 0, 0}, 0.0f, 0.0f, 0.2f, true, 1000, 0, 0}),
    GAMIC_F(GamicParticleEmitter, texture), GAMIC_F(GamicParticleEmitter, color),
    GAMIC_F(GamicParticleEmitter, rate), GAMIC_F(GamicParticleEmitter, emitting),
    GAMIC_F(GamicParticleEmitter, burst), GAMIC_F(GamicParticleEmitter, lifetime),
    GAMIC_F(GamicParticleEmitter, speed), GAMIC_F(GamicParticleEmitter, velocity),
    GAMIC_F(GamicParticleEmitter, drag), GAMIC_F(GamicParticleEmitter, gravity),
    GAMIC_F(GamicParticleEmitter, size), GAMIC_F(GamicParticleEmitter, additive),
    GAMIC_F(GamicParticleEmitter, max_particles), GAMIC_F(GamicParticleEmitter, seed),
    GAMIC_F(GamicParticleEmitter, alive))

GAMIC_REFLECT_EX(GamicTrail, "Trail", (GamicTrail{0.3f, 0.35f, {1, 1, 1, 1}, {0}, true, 0.02f, false, 0}),
                 GAMIC_F(GamicTrail, width), GAMIC_F(GamicTrail, lifetime), GAMIC_F(GamicTrail, color),
                 GAMIC_F(GamicTrail, texture), GAMIC_F(GamicTrail, additive),
                 GAMIC_F(GamicTrail, min_distance), GAMIC_F(GamicTrail, clear), GAMIC_F(GamicTrail, points))

GAMIC_REFLECT_EX(GamicPostProcess, "PostProcess", (GamicPostProcess{0.0f, 1.0f, 1.0f, false, {0}, {}}),
                 GAMIC_F(GamicPostProcess, bloom_strength), GAMIC_F(GamicPostProcess, bloom_threshold),
                 GAMIC_F(GamicPostProcess, bloom_radius), GAMIC_F(GamicPostProcess, output_srgb),
                 GAMIC_F(GamicPostProcess, material), GAMIC_F(GamicPostProcess, params))

GAMIC_REFLECT_EX(GamicCamera, "Camera", (GamicCamera{60.0f, 0.1f, 500.0f, 0.0f, 0.0f, true}),
                 GAMIC_F(GamicCamera, fov_y_deg), GAMIC_F(GamicCamera, near_plane),
                 GAMIC_F(GamicCamera, far_plane), GAMIC_F(GamicCamera, ortho_height),
                 GAMIC_F(GamicCamera, fog_density), GAMIC_F(GamicCamera, active))

GAMIC_REFLECT_EX(GamicDirectionalLight, "DirectionalLight",
                 (GamicDirectionalLight{
                     {-0.35f, -1.0f, -0.45f}, {1, 0.97f, 0.9f, 1}, 1.0f, {0.28f, 0.3f, 0.36f, 1}, 25.0f}),
                 GAMIC_F(GamicDirectionalLight, direction), GAMIC_F(GamicDirectionalLight, color),
                 GAMIC_F(GamicDirectionalLight, intensity), GAMIC_F(GamicDirectionalLight, ambient),
                 GAMIC_F(GamicDirectionalLight, shadow_extent))

GAMIC_REFLECT_EX(GamicRigidBody, "RigidBody",
                 (GamicRigidBody{
                     0, 0, {0.5f, 0.5f, 0.5f}, 0.5f, 0.5f, 0.0f, 0.5f, 0.0f, {0, 0, 0}, {0, 0, 0}, false}),
                 GAMIC_F_ENUM(GamicRigidBody, motion, "static|dynamic|kinematic"),
                 GAMIC_F_ENUM(GamicRigidBody, shape, "box|sphere|capsule"),
                 GAMIC_F(GamicRigidBody, half_extents), GAMIC_F(GamicRigidBody, radius),
                 GAMIC_F(GamicRigidBody, half_height), GAMIC_F(GamicRigidBody, mass),
                 GAMIC_F(GamicRigidBody, friction), GAMIC_F(GamicRigidBody, restitution),
                 GAMIC_F(GamicRigidBody, linear_velocity), GAMIC_F(GamicRigidBody, angular_velocity),
                 GAMIC_F(GamicRigidBody, is_sensor))

GAMIC_REFLECT_EX(GamicCharacterController, "CharacterController",
                 (GamicCharacterController{0.4f, 0.5f, 50.0f, 1.0f, {0, 0, 0}, false}),
                 GAMIC_F(GamicCharacterController, radius), GAMIC_F(GamicCharacterController, half_height),
                 GAMIC_F(GamicCharacterController, max_slope_deg),
                 GAMIC_F(GamicCharacterController, gravity_scale),
                 GAMIC_F(GamicCharacterController, velocity), GAMIC_F(GamicCharacterController, on_ground))

GAMIC_REFLECT_EX(GamicAttachment, "Attachment", (GamicAttachment{0, "", {0, 0, 0}, {0, 0, 0, 1}}),
                 GAMIC_F_ENTITY(GamicAttachment, target), GAMIC_F(GamicAttachment, joint),
                 GAMIC_F(GamicAttachment, offset), GAMIC_F(GamicAttachment, rotation))
GAMIC_REFLECT_EX(GamicLimbIK, "LimbIK", (GamicLimbIK{}), GAMIC_F(GamicLimbIK, joint),
                 GAMIC_F(GamicLimbIK, target), GAMIC_F(GamicLimbIK, hint), GAMIC_F(GamicLimbIK, weight))
GAMIC_REFLECT_EX(GamicAnimator, "Animator",
                 (GamicAnimator{"", 0.0f, 1.0f, true, true, 0.0f, {0}, "", 0.0f, 1.0f, ""}),
                 GAMIC_F(GamicAnimator, clip), GAMIC_F(GamicAnimator, time), GAMIC_F(GamicAnimator, speed),
                 GAMIC_F(GamicAnimator, loop), GAMIC_F(GamicAnimator, playing), GAMIC_F(GamicAnimator, fade),
                 GAMIC_F(GamicAnimator, library), GAMIC_F(GamicAnimator, fading),
                 GAMIC_F(GamicAnimator, fading_time), GAMIC_F(GamicAnimator, blend),
                 GAMIC_F(GamicAnimator, last))

namespace gamic {
// Short aliases for game code.
using Transform = GamicTransform;
using Sprite = GamicSprite;
using SpriteAnimator = GamicSpriteAnimator;
using MeshRenderer = GamicMeshRenderer;
using PostProcess = GamicPostProcess;
using ParticleEmitter = GamicParticleEmitter;
using Trail = GamicTrail;
using Camera = GamicCamera;
using DirectionalLight = GamicDirectionalLight;
using RigidBody = GamicRigidBody;
using CharacterController = GamicCharacterController;
using Animator = GamicAnimator;
using Attachment = GamicAttachment;
using LimbIK = GamicLimbIK;

// Plays a clip (sheet frame indices) on a SpriteAnimator. Restarts it only when it differs from the current
// clip, so calling it every tick with the same walk keeps the walk going.
inline void sprite_play(SpriteAnimator& a, std::initializer_list<int> frames, float fps, bool loop = true)
{
    const int n = static_cast<int>(std::min<size_t>(frames.size(), 16));
    bool same = n == a.count && fps == a.fps && loop == a.loop && a.playing;
    for (int i = 0; i < n && same; ++i)
    {
        same = a.frames[i] == frames.begin()[i];
    }
    if (same)
    {
        return;
    }
    for (int i = 0; i < n; ++i)
    {
        a.frames[i] = frames.begin()[i];
    }
    a.count = n, a.fps = fps, a.loop = loop, a.playing = true, a.time = 0;
}
} // namespace gamic
