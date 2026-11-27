// game.h — header-only C++ layer over game_api.h: reflection macros, typed ECS helpers, RNG,
// logging. Shared by engine and game; nothing here crosses the ABI except plain C data.
#pragma once

#include <engine/game_api.h>
#include <engine/math.h>

#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace vibe {

// ---- Hashing / ids ----------------------------------------------------------------------------
constexpr uint32_t fnv1a(const char* s) {
    uint32_t h = 2166136261u;
    while (*s) {
        h ^= static_cast<uint8_t>(*s++);
        h *= 16777619u;
    }
    return h;
}
constexpr VibeActionId action_id(const char* name) { return fnv1a(name); }

constexpr VibeColor rgba(float r, float g, float b, float a = 1.0f) { return {r, g, b, a}; }
constexpr VibeColor kWhite = rgba(1, 1, 1);

// ---- Reflection -------------------------------------------------------------------------------
namespace detail {
template <class T> struct FieldTraits; // unsupported field type: use VIBE_F_BYTES or a supported type
#define VIBE_DETAIL_TRAIT(CType, Enum)                                                                             \
    template <> struct FieldTraits<CType> {                                                                        \
        static constexpr VibeFieldType type = Enum;                                                                \
        static constexpr uint32_t count = 1;                                                                       \
    };
VIBE_DETAIL_TRAIT(float, VIBE_FIELD_F32)
VIBE_DETAIL_TRAIT(int32_t, VIBE_FIELD_I32)
VIBE_DETAIL_TRAIT(uint32_t, VIBE_FIELD_U32)
VIBE_DETAIL_TRAIT(uint64_t, VIBE_FIELD_U64)
VIBE_DETAIL_TRAIT(bool, VIBE_FIELD_BOOL)
VIBE_DETAIL_TRAIT(VibeVec2, VIBE_FIELD_VEC2)
VIBE_DETAIL_TRAIT(Vec2, VIBE_FIELD_VEC2)
VIBE_DETAIL_TRAIT(VibeVec3, VIBE_FIELD_VEC3)
VIBE_DETAIL_TRAIT(Vec3, VIBE_FIELD_VEC3)
VIBE_DETAIL_TRAIT(VibeQuat, VIBE_FIELD_QUAT)
VIBE_DETAIL_TRAIT(Quat, VIBE_FIELD_QUAT)
VIBE_DETAIL_TRAIT(VibeColor, VIBE_FIELD_COLOR)
VIBE_DETAIL_TRAIT(VibeMesh, VIBE_FIELD_MESH)
VIBE_DETAIL_TRAIT(VibeTexture, VIBE_FIELD_TEXTURE)
VIBE_DETAIL_TRAIT(VibeSound, VIBE_FIELD_SOUND)
#undef VIBE_DETAIL_TRAIT
template <class T, size_t N> struct FieldTraits<T[N]> {
    static constexpr VibeFieldType type = FieldTraits<T>::type;
    static constexpr uint32_t count = static_cast<uint32_t>(N);
};
template <size_t N> struct FieldTraits<char[N]> {
    static constexpr VibeFieldType type = VIBE_FIELD_STRING;
    static constexpr uint32_t count = 1;
};

template <class F> constexpr VibeFieldDesc make_field(const char* name, size_t offset, const char* enums = nullptr) {
    return {name, FieldTraits<F>::type, static_cast<uint32_t>(offset), static_cast<uint32_t>(sizeof(F)),
            FieldTraits<F>::count, enums};
}
template <class F> constexpr VibeFieldDesc make_field_as(const char* name, size_t offset, VibeFieldType type) {
    return {name, type, static_cast<uint32_t>(offset), static_cast<uint32_t>(sizeof(F)), 1, nullptr};
}
} // namespace detail

// Field descriptors. T is the struct, f the member.
#define VIBE_F(T, f) ::vibe::detail::make_field<decltype(T::f)>(#f, offsetof(T, f))
#define VIBE_F_ENUM(T, f, names) ::vibe::detail::make_field<decltype(T::f)>(#f, offsetof(T, f), names)
#define VIBE_F_ENTITY(T, f) ::vibe::detail::make_field_as<decltype(T::f)>(#f, offsetof(T, f), VIBE_FIELD_ENTITY)
#define VIBE_F_BYTES(T, f) ::vibe::detail::make_field_as<decltype(T::f)>(#f, offsetof(T, f), VIBE_FIELD_BYTES)

// Declare reflection for a struct. Use in the same namespace as T (found by ADL):
//   struct Health { float current = 100; float max = 100; };
//   VIBE_REFLECT(Health, VIBE_F(Health, current), VIBE_F(Health, max))
// Defaults come from T's default member initializers.
#define VIBE_REFLECT(T, ...) VIBE_REFLECT_EX(T, #T, T{}, __VA_ARGS__)
#define VIBE_REFLECT_EX(T, NAME, DEFAULTS, ...)                                                                    \
    [[maybe_unused]] inline const VibeTypeDesc& vibe_reflect(T*) {                                                 \
        static const T kDefaults = DEFAULTS;                                                                       \
        static const VibeFieldDesc kFields[] = {__VA_ARGS__};                                                      \
        static const VibeTypeDesc kDesc = {NAME,    static_cast<uint32_t>(sizeof(T)),                              \
                                           static_cast<uint32_t>(alignof(T)), kFields,                             \
                                           static_cast<uint32_t>(sizeof(kFields) / sizeof(kFields[0])), &kDefaults}; \
        return kDesc;                                                                                              \
    }

template <class T> const VibeTypeDesc& type_desc() { return vibe_reflect(static_cast<T*>(nullptr)); }
template <class T> VibeComponentId component_id() {
    static const VibeComponentId id = fnv1a(type_desc<T>().name);
    return id;
}

// ---- Deterministic RNG (PCG32). Trivially copyable: store it in game state (VIBE_F_BYTES). --------
struct Rng {
    uint64_t state = 0x853c49e6748fea9bULL;
    uint64_t inc = 0xda3e39cb94b95bdbULL;

    void seed(uint64_t seed_value, uint64_t stream = 54u) {
        state = 0;
        inc = (stream << 1u) | 1u;
        next_u32();
        state += seed_value;
        next_u32();
    }
    uint32_t next_u32() {
        uint64_t old = state;
        state = old * 6364136223846793005ULL + inc;
        auto xorshifted = static_cast<uint32_t>(((old >> 18u) ^ old) >> 27u);
        auto rot = static_cast<uint32_t>(old >> 59u);
        return (xorshifted >> rot) | (xorshifted << ((~rot + 1u) & 31u));
    }
    float next_float() { return static_cast<float>(next_u32() >> 8) * (1.0f / 16777216.0f); } // [0,1)
    float range(float lo, float hi) { return lo + (hi - lo) * next_float(); }
};

// ---- Logging ----------------------------------------------------------------------------------
#if defined(__clang__) || defined(__GNUC__)
__attribute__((format(printf, 3, 4)))
#endif
inline void logf(const VibeEngineAPI* api, VibeLogLevel level, const char* fmt, ...) {
    char buf[1024];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    api->log(level, buf);
}

// ---- Typed ECS access -------------------------------------------------------------------------
// Thin, stateless wrapper: construct one per call (`vibe::Ecs ecs{api};`). Never store in state.
struct Ecs {
    const VibeEngineAPI* api;

    VibeEntity create(const char* name = nullptr) const { return api->create_entity(name); }
    void destroy(VibeEntity e) const { api->destroy_entity(e); }
    bool alive(VibeEntity e) const { return api->is_alive(e); }
    VibeEntity find(const char* name) const { return api->find_entity(name); }

    template <class T> T* get(VibeEntity e) const { return static_cast<T*>(api->get_component(e, component_id<T>())); }
    template <class T> T* add(VibeEntity e) const { return static_cast<T*>(api->add_component(e, component_id<T>())); }
    template <class T> bool remove(VibeEntity e) const { return api->remove_component(e, component_id<T>()); }
    template <class T> bool has(VibeEntity e) const { return get<T>(e) != nullptr; }

    template <class... Ts> std::vector<VibeEntity> query() const {
        const VibeComponentId ids[] = {component_id<Ts>()...};
        std::vector<VibeEntity> out(64);
        uint32_t n = api->query(ids, sizeof...(Ts), out.data(), static_cast<uint32_t>(out.size()));
        if (n > out.size()) {
            out.resize(n);
            n = api->query(ids, sizeof...(Ts), out.data(), static_cast<uint32_t>(out.size()));
        }
        out.resize(n);
        return out;
    }
    // f(entity, T1&, T2&, ...). Components are re-fetched per entity, so f may add/remove/destroy.
    template <class... Ts, class F> void each(F&& f) const {
        for (VibeEntity e : query<Ts...>()) {
            if (!((get<Ts>(e) != nullptr) && ...)) continue;
            f(e, *get<Ts>(e)...);
        }
    }
};

inline void debug_box(const VibeEngineAPI* api, Vec3 center, Vec3 half, Quat rot, VibeColor color) {
    Vec3 c[8];
    for (int i = 0; i < 8; ++i)
        c[i] = center + rotate(rot, Vec3{(i & 1) ? half.x : -half.x, (i & 2) ? half.y : -half.y, (i & 4) ? half.z : -half.z});
    const int edges[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    for (auto& e : edges) api->debug_line(c[e[0]], c[e[1]], color);
}
inline void debug_circle(const VibeEngineAPI* api, Vec3 center, Vec3 axis_a, Vec3 axis_b, float r, VibeColor color) {
    const int n = 24;
    for (int i = 0; i < n; ++i) {
        float a0 = static_cast<float>(i) / n * 2 * kPi, a1 = static_cast<float>(i + 1) / n * 2 * kPi;
        api->debug_line(center + (axis_a * std::cos(a0) + axis_b * std::sin(a0)) * r,
                        center + (axis_a * std::cos(a1) + axis_b * std::sin(a1)) * r, color);
    }
}
inline void debug_sphere(const VibeEngineAPI* api, Vec3 center, float r, VibeColor color) {
    debug_circle(api, center, {1, 0, 0}, {0, 1, 0}, r, color);
    debug_circle(api, center, {1, 0, 0}, {0, 0, 1}, r, color);
    debug_circle(api, center, {0, 1, 0}, {0, 0, 1}, r, color);
}

} // namespace vibe

// ---- Reflection for built-in components (global namespace, ADL on the C structs) --------------
VIBE_REFLECT_EX(VibeTransform, "Transform", (VibeTransform{{0, 0, 0}, {0, 0, 0, 1}, {1, 1, 1}}),
                VIBE_F(VibeTransform, position), VIBE_F(VibeTransform, rotation), VIBE_F(VibeTransform, scale))

VIBE_REFLECT_EX(VibeSprite, "Sprite", (VibeSprite{{0}, {1, 1}, {1, 1, 1, 1}, {0, 0}, {0, 0}, 0}),
                VIBE_F(VibeSprite, texture), VIBE_F(VibeSprite, size), VIBE_F(VibeSprite, color),
                VIBE_F(VibeSprite, uv_min), VIBE_F(VibeSprite, uv_max), VIBE_F(VibeSprite, order))

VIBE_REFLECT_EX(VibeMeshRenderer, "MeshRenderer", (VibeMeshRenderer{{0}, {0}, {1, 1, 1, 1}, 0.0f, true, true}),
                VIBE_F(VibeMeshRenderer, mesh), VIBE_F(VibeMeshRenderer, texture), VIBE_F(VibeMeshRenderer, color),
                VIBE_F(VibeMeshRenderer, emissive), VIBE_F(VibeMeshRenderer, cast_shadows),
                VIBE_F(VibeMeshRenderer, visible))

VIBE_REFLECT_EX(VibeCamera, "Camera", (VibeCamera{60.0f, 0.1f, 500.0f, 0.0f, 0.0f, true}),
                VIBE_F(VibeCamera, fov_y_deg), VIBE_F(VibeCamera, near_plane), VIBE_F(VibeCamera, far_plane),
                VIBE_F(VibeCamera, ortho_height), VIBE_F(VibeCamera, fog_density), VIBE_F(VibeCamera, active))

VIBE_REFLECT_EX(VibeDirectionalLight, "DirectionalLight",
                (VibeDirectionalLight{{-0.35f, -1.0f, -0.45f}, {1, 0.97f, 0.9f, 1}, 1.0f, {0.28f, 0.3f, 0.36f, 1}, 25.0f}),
                VIBE_F(VibeDirectionalLight, direction), VIBE_F(VibeDirectionalLight, color),
                VIBE_F(VibeDirectionalLight, intensity), VIBE_F(VibeDirectionalLight, ambient),
                VIBE_F(VibeDirectionalLight, shadow_extent))

VIBE_REFLECT_EX(VibeRigidBody, "RigidBody",
                (VibeRigidBody{0, 0, {0.5f, 0.5f, 0.5f}, 0.5f, 0.5f, 0.0f, 0.5f, 0.0f, {0, 0, 0}, {0, 0, 0}, false}),
                VIBE_F_ENUM(VibeRigidBody, motion, "static|dynamic|kinematic"),
                VIBE_F_ENUM(VibeRigidBody, shape, "box|sphere|capsule"), VIBE_F(VibeRigidBody, half_extents),
                VIBE_F(VibeRigidBody, radius), VIBE_F(VibeRigidBody, half_height), VIBE_F(VibeRigidBody, mass),
                VIBE_F(VibeRigidBody, friction), VIBE_F(VibeRigidBody, restitution),
                VIBE_F(VibeRigidBody, linear_velocity), VIBE_F(VibeRigidBody, angular_velocity),
                VIBE_F(VibeRigidBody, is_sensor))

VIBE_REFLECT_EX(VibeCharacterController, "CharacterController",
                (VibeCharacterController{0.4f, 0.5f, 50.0f, 1.0f, {0, 0, 0}, false}),
                VIBE_F(VibeCharacterController, radius), VIBE_F(VibeCharacterController, half_height),
                VIBE_F(VibeCharacterController, max_slope_deg), VIBE_F(VibeCharacterController, gravity_scale),
                VIBE_F(VibeCharacterController, velocity), VIBE_F(VibeCharacterController, on_ground))

VIBE_REFLECT_EX(VibeAnimator, "Animator", (VibeAnimator{"", 0.0f, 1.0f, true, true}), VIBE_F(VibeAnimator, clip),
                VIBE_F(VibeAnimator, time), VIBE_F(VibeAnimator, speed), VIBE_F(VibeAnimator, loop),
                VIBE_F(VibeAnimator, playing))

namespace vibe {
// Short aliases for game code.
using Transform = VibeTransform;
using Sprite = VibeSprite;
using MeshRenderer = VibeMeshRenderer;
using Camera = VibeCamera;
using DirectionalLight = VibeDirectionalLight;
using RigidBody = VibeRigidBody;
using CharacterController = VibeCharacterController;
using Animator = VibeAnimator;
} // namespace vibe
