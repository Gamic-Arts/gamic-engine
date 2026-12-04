// math.h — small header-only math library shared by engine and game.
// Conventions: right-handed, +Y up, cameras look down -Z, column-major matrices, clip depth 0..1.
#pragma once

#include <gamic/game_api.h>

#include <cmath>

namespace gamic {

constexpr float kPi = 3.14159265358979f;
constexpr float deg_to_rad(float d)
{
    return d * (kPi / 180.0f);
}
constexpr float rad_to_deg(float r)
{
    return r * (180.0f / kPi);
}
constexpr float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}
constexpr float lerpf(float a, float b, float t)
{
    return a + (b - a) * t;
}

// ---- Vec2 -------------------------------------------------------------------------------------
struct Vec2
{
    float x = 0;
    float y = 0;
    constexpr Vec2() = default;
    constexpr Vec2(float x_, float y_) : x(x_), y(y_) {}
    constexpr Vec2(GamicVec2 v) : x(v.x), y(v.y) {}
    constexpr operator GamicVec2() const { return {x, y}; }
    constexpr Vec2 operator+(Vec2 o) const { return {x + o.x, y + o.y}; }
    constexpr Vec2 operator-(Vec2 o) const { return {x - o.x, y - o.y}; }
    constexpr Vec2 operator*(float s) const { return {x * s, y * s}; }
    constexpr Vec2& operator+=(Vec2 o) { return x += o.x, y += o.y, *this; }
    constexpr Vec2& operator-=(Vec2 o) { return x -= o.x, y -= o.y, *this; }
    constexpr Vec2& operator*=(float s) { return x *= s, y *= s, *this; }
};
constexpr float dot(Vec2 a, Vec2 b)
{
    return a.x * b.x + a.y * b.y;
}
inline float length(Vec2 v)
{
    return std::sqrt(dot(v, v));
}
inline Vec2 normalize_or_zero(Vec2 v)
{
    float l = length(v);
    return l > 1e-6f ? v * (1.0f / l) : Vec2{};
}
constexpr Vec2 lerp(Vec2 a, Vec2 b, float t)
{
    return a + (b - a) * t;
}

// ---- Vec3 -------------------------------------------------------------------------------------
struct Vec3
{
    float x = 0;
    float y = 0;
    float z = 0;
    constexpr Vec3() = default;
    constexpr Vec3(float x_, float y_, float z_) : x(x_), y(y_), z(z_) {}
    constexpr Vec3(GamicVec3 v) : x(v.x), y(v.y), z(v.z) {}
    constexpr operator GamicVec3() const { return {x, y, z}; }
    constexpr Vec3 operator+(Vec3 o) const { return {x + o.x, y + o.y, z + o.z}; }
    constexpr Vec3 operator-(Vec3 o) const { return {x - o.x, y - o.y, z - o.z}; }
    constexpr Vec3 operator-() const { return {-x, -y, -z}; }
    constexpr Vec3 operator*(float s) const { return {x * s, y * s, z * s}; }
    constexpr Vec3 operator*(Vec3 o) const { return {x * o.x, y * o.y, z * o.z}; }
    constexpr Vec3& operator+=(Vec3 o) { return x += o.x, y += o.y, z += o.z, *this; }
    constexpr Vec3& operator-=(Vec3 o) { return x -= o.x, y -= o.y, z -= o.z, *this; }
    constexpr Vec3& operator*=(float s) { return x *= s, y *= s, z *= s, *this; }
};
constexpr float dot(Vec3 a, Vec3 b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
constexpr Vec3 cross(Vec3 a, Vec3 b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline float length(Vec3 v)
{
    return std::sqrt(dot(v, v));
}
inline Vec3 normalize_or_zero(Vec3 v)
{
    float l = length(v);
    return l > 1e-6f ? v * (1.0f / l) : Vec3{};
}
constexpr Vec3 lerp(Vec3 a, Vec3 b, float t)
{
    return a + (b - a) * t;
}

// ---- Quat -------------------------------------------------------------------------------------
struct Quat
{
    float x = 0;
    float y = 0;
    float z = 0;
    float w = 1;
    constexpr Quat() = default;
    constexpr Quat(float x_, float y_, float z_, float w_) : x(x_), y(y_), z(z_), w(w_) {}
    constexpr Quat(GamicQuat q) : x(q.x), y(q.y), z(q.z), w(q.w) {}
    constexpr operator GamicQuat() const { return {x, y, z, w}; }
    constexpr Quat operator*(Quat o) const
    {
        return {w * o.x + x * o.w + y * o.z - z * o.y, w * o.y - x * o.z + y * o.w + z * o.x,
                w * o.z + x * o.y - y * o.x + z * o.w, w * o.w - x * o.x - y * o.y - z * o.z};
    }
};
inline Quat quat_axis_angle(Vec3 axis, float radians)
{
    Vec3 a = normalize_or_zero(axis);
    float s = std::sin(radians * 0.5f);
    return {a.x * s, a.y * s, a.z * s, std::cos(radians * 0.5f)};
}
// Euler angles in radians, applied yaw (Y) * pitch (X) * roll (Z).
inline Quat quat_euler(float pitch, float yaw, float roll)
{
    return quat_axis_angle({0, 1, 0}, yaw) * quat_axis_angle({1, 0, 0}, pitch) *
           quat_axis_angle({0, 0, 1}, roll);
}
inline Quat normalize(Quat q)
{
    float l = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    return l > 1e-9f ? Quat{q.x / l, q.y / l, q.z / l, q.w / l} : Quat{};
}
inline Vec3 rotate(Quat q, Vec3 v)
{
    Vec3 u{q.x, q.y, q.z};
    Vec3 t = cross(u, v) * 2.0f;
    return v + t * q.w + cross(u, t);
}
inline Quat nlerp(Quat a, Quat b, float t)
{
    float d = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    float s = d < 0 ? -1.0f : 1.0f;
    return normalize(
        {lerpf(a.x, b.x * s, t), lerpf(a.y, b.y * s, t), lerpf(a.z, b.z * s, t), lerpf(a.w, b.w * s, t)});
}

// ---- Mat4 (column-major: m[col*4 + row]) ------------------------------------------------------
struct Mat4
{
    float m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    float& at(int row, int col) { return m[col * 4 + row]; }
    float at(int row, int col) const { return m[col * 4 + row]; }
};
inline Mat4 operator*(const Mat4& a, const Mat4& b)
{
    Mat4 r;
    for (int c = 0; c < 4; ++c)
    {
        for (int rr = 0; rr < 4; ++rr)
        {
            float s = 0;
            for (int k = 0; k < 4; ++k)
            {
                s += a.at(rr, k) * b.at(k, c);
            }
            r.at(rr, c) = s;
        }
    }
    return r;
}
inline Vec3 transform_point(const Mat4& a, Vec3 p)
{
    float x = a.at(0, 0) * p.x + a.at(0, 1) * p.y + a.at(0, 2) * p.z + a.at(0, 3);
    float y = a.at(1, 0) * p.x + a.at(1, 1) * p.y + a.at(1, 2) * p.z + a.at(1, 3);
    float z = a.at(2, 0) * p.x + a.at(2, 1) * p.y + a.at(2, 2) * p.z + a.at(2, 3);
    float w = a.at(3, 0) * p.x + a.at(3, 1) * p.y + a.at(3, 2) * p.z + a.at(3, 3);
    return w != 0 && w != 1 ? Vec3{x / w, y / w, z / w} : Vec3{x, y, z};
}
// Direction (w = 0): rotation/scale only, no translation.
inline Vec3 transform_dir(const Mat4& a, Vec3 d)
{
    return {a.at(0, 0) * d.x + a.at(0, 1) * d.y + a.at(0, 2) * d.z,
            a.at(1, 0) * d.x + a.at(1, 1) * d.y + a.at(1, 2) * d.z,
            a.at(2, 0) * d.x + a.at(2, 1) * d.y + a.at(2, 2) * d.z};
}
inline Mat4 mat4_trs(Vec3 t, Quat q, Vec3 s)
{
    Mat4 r;
    float xx = q.x * q.x;
    float yy = q.y * q.y;
    float zz = q.z * q.z;
    float xy = q.x * q.y;
    float xz = q.x * q.z;
    float yz = q.y * q.z;
    float wx = q.w * q.x;
    float wy = q.w * q.y;
    float wz = q.w * q.z;
    r.at(0, 0) = (1 - 2 * (yy + zz)) * s.x;
    r.at(0, 1) = 2 * (xy - wz) * s.y;
    r.at(0, 2) = 2 * (xz + wy) * s.z;
    r.at(1, 0) = 2 * (xy + wz) * s.x;
    r.at(1, 1) = (1 - 2 * (xx + zz)) * s.y;
    r.at(1, 2) = 2 * (yz - wx) * s.z;
    r.at(2, 0) = 2 * (xz - wy) * s.x;
    r.at(2, 1) = 2 * (yz + wx) * s.y;
    r.at(2, 2) = (1 - 2 * (xx + yy)) * s.z;
    r.at(0, 3) = t.x;
    r.at(1, 3) = t.y;
    r.at(2, 3) = t.z;
    return r;
}
inline Mat4 mat4_perspective(float fov_y_rad, float aspect, float znear, float zfar)
{
    Mat4 r{};
    for (float& v : r.m)
    {
        v = 0;
    }
    float f = 1.0f / std::tan(fov_y_rad * 0.5f);
    r.at(0, 0) = f / aspect;
    r.at(1, 1) = f;
    r.at(2, 2) = zfar / (znear - zfar);
    r.at(2, 3) = znear * zfar / (znear - zfar);
    r.at(3, 2) = -1;
    return r;
}
inline Mat4 mat4_ortho(float l, float r_, float b, float t, float znear, float zfar)
{
    Mat4 r;
    r.at(0, 0) = 2 / (r_ - l);
    r.at(1, 1) = 2 / (t - b);
    r.at(2, 2) = 1 / (znear - zfar);
    r.at(0, 3) = -(r_ + l) / (r_ - l);
    r.at(1, 3) = -(t + b) / (t - b);
    r.at(2, 3) = znear / (znear - zfar);
    return r;
}
inline Mat4 mat4_look_at(Vec3 eye, Vec3 target, Vec3 up)
{
    Vec3 f = normalize_or_zero(target - eye);
    Vec3 s = normalize_or_zero(cross(f, up));
    if (dot(s, s) < 1e-6f)
    {
        s = normalize_or_zero(cross(f, Vec3{1, 0, 0}));
    }
    Vec3 u = cross(s, f);
    Mat4 r;
    r.at(0, 0) = s.x;
    r.at(0, 1) = s.y;
    r.at(0, 2) = s.z;
    r.at(0, 3) = -dot(s, eye);
    r.at(1, 0) = u.x;
    r.at(1, 1) = u.y;
    r.at(1, 2) = u.z;
    r.at(1, 3) = -dot(u, eye);
    r.at(2, 0) = -f.x;
    r.at(2, 1) = -f.y;
    r.at(2, 2) = -f.z;
    r.at(2, 3) = dot(f, eye);
    return r;
}
// Rigid inverse for view matrices built from rotation + translation.
inline Mat4 mat4_view_from_transform(Vec3 position, Quat rotation)
{
    Vec3 fwd = rotate(rotation, {0, 0, -1});
    Vec3 up = rotate(rotation, {0, 1, 0});
    return mat4_look_at(position, position + fwd, up);
}

} // namespace gamic
