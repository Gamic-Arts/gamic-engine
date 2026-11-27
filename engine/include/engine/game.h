// game.h — header-only C++ conveniences for game code. Nothing here crosses the ABI.
#pragma once

#include <engine/game_api.h>

#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>

namespace vibe {

// ---- Action ids -------------------------------------------------------------------------------
constexpr uint32_t fnv1a(const char* s) {
    uint32_t h = 2166136261u;
    while (*s) {
        h ^= static_cast<uint8_t>(*s++);
        h *= 16777619u;
    }
    return h;
}
constexpr VibeActionId action_id(const char* name) { return fnv1a(name); }

// ---- Math -------------------------------------------------------------------------------------
struct Vec2 {
    float x = 0, y = 0;
    constexpr Vec2() = default;
    constexpr Vec2(float x_, float y_) : x(x_), y(y_) {}
    constexpr Vec2(VibeVec2 v) : x(v.x), y(v.y) {}
    constexpr operator VibeVec2() const { return {x, y}; }
    constexpr Vec2 operator+(Vec2 o) const { return {x + o.x, y + o.y}; }
    constexpr Vec2 operator-(Vec2 o) const { return {x - o.x, y - o.y}; }
    constexpr Vec2 operator*(float s) const { return {x * s, y * s}; }
    constexpr Vec2& operator+=(Vec2 o) { return x += o.x, y += o.y, *this; }
    constexpr Vec2& operator-=(Vec2 o) { return x -= o.x, y -= o.y, *this; }
    constexpr Vec2& operator*=(float s) { return x *= s, y *= s, *this; }
};
constexpr float dot(Vec2 a, Vec2 b) { return a.x * b.x + a.y * b.y; }
inline float length(Vec2 v) { return std::sqrt(dot(v, v)); }
inline Vec2 normalize_or_zero(Vec2 v) {
    float l = length(v);
    return l > 1e-6f ? v * (1.0f / l) : Vec2{};
}
constexpr Vec2 lerp(Vec2 a, Vec2 b, float t) { return a + (b - a) * t; }
constexpr float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

constexpr VibeColor rgba(float r, float g, float b, float a = 1.0f) { return {r, g, b, a}; }
constexpr VibeColor kWhite = rgba(1, 1, 1);

// ---- Deterministic RNG (PCG32). Trivially copyable: store it in game state. --------------------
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

// ---- Logging helper ---------------------------------------------------------------------------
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

} // namespace vibe
