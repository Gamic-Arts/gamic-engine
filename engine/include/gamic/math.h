// math.h — small header-only math library shared by the engine and games: Vec2, Vec3, Quat, Mat4.
// Conventions: right-handed, +Y up, cameras look down -Z, column-major matrices, clip depth 0..1.
// The types convert to and from the C API's (GamicVec2, GamicVec3, GamicQuat) implicitly.
#pragma once

#include <gamic/game_api.h>

#include <cmath>

namespace gamic {

constexpr float kPi = 3.14159265358979f;

// Degrees to radians.
constexpr float deg_to_rad(float degrees)
{
    return degrees * (kPi / 180.0f);
}

// Radians to degrees.
constexpr float rad_to_deg(float radians)
{
    return radians * (180.0f / kPi);
}

// value limited to min_value..max_value.
constexpr float clampf(float value, float min_value, float max_value)
{
    if (value < min_value)
    {
        return min_value;
    }
    if (value > max_value)
    {
        return max_value;
    }
    return value;
}

// The value a fraction t (0..1) of the way from a to b.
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
    constexpr Vec2(float x_value, float y_value) : x(x_value), y(y_value) {}
    constexpr Vec2(GamicVec2 value) : x(value.x), y(value.y) {}
    constexpr operator GamicVec2() const { return {x, y}; }
    constexpr Vec2 operator+(Vec2 other) const { return {x + other.x, y + other.y}; }
    constexpr Vec2 operator-(Vec2 other) const { return {x - other.x, y - other.y}; }
    constexpr Vec2 operator*(float scale) const { return {x * scale, y * scale}; }
    constexpr Vec2& operator+=(Vec2 other) { return *this = *this + other; }
    constexpr Vec2& operator-=(Vec2 other) { return *this = *this - other; }
    constexpr Vec2& operator*=(float scale) { return *this = *this * scale; }
};

// The dot product: |a| |b| cos(angle between them).
constexpr float dot(Vec2 a, Vec2 b)
{
    return a.x * b.x + a.y * b.y;
}

// The vector's length.
inline float length(Vec2 vector)
{
    return std::sqrt(dot(vector, vector));
}

// The vector scaled to length 1; a (near) zero vector stays zero.
inline Vec2 normalize_or_zero(Vec2 vector)
{
    const float size = length(vector);
    return size > 1e-6f ? vector * (1.0f / size) : Vec2{};
}

// The point a fraction t (0..1) of the way from a to b.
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
    constexpr Vec3(float x_value, float y_value, float z_value) : x(x_value), y(y_value), z(z_value) {}
    constexpr Vec3(GamicVec3 value) : x(value.x), y(value.y), z(value.z) {}
    constexpr operator GamicVec3() const { return {x, y, z}; }
    constexpr Vec3 operator+(Vec3 other) const { return {x + other.x, y + other.y, z + other.z}; }
    constexpr Vec3 operator-(Vec3 other) const { return {x - other.x, y - other.y, z - other.z}; }
    constexpr Vec3 operator-() const { return {-x, -y, -z}; }
    constexpr Vec3 operator*(float scale) const { return {x * scale, y * scale, z * scale}; }
    // Component by component (a scale per axis).
    constexpr Vec3 operator*(Vec3 other) const { return {x * other.x, y * other.y, z * other.z}; }
    constexpr Vec3& operator+=(Vec3 other) { return *this = *this + other; }
    constexpr Vec3& operator-=(Vec3 other) { return *this = *this - other; }
    constexpr Vec3& operator*=(float scale) { return *this = *this * scale; }
};

// The dot product: |a| |b| cos(angle between them).
constexpr float dot(Vec3 a, Vec3 b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

// The cross product: perpendicular to a and b (right-handed), length |a| |b| sin(angle).
constexpr Vec3 cross(Vec3 a, Vec3 b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

// The vector's length.
inline float length(Vec3 vector)
{
    return std::sqrt(dot(vector, vector));
}

// The vector scaled to length 1; a (near) zero vector stays zero.
inline Vec3 normalize_or_zero(Vec3 vector)
{
    const float size = length(vector);
    return size > 1e-6f ? vector * (1.0f / size) : Vec3{};
}

// The point a fraction t (0..1) of the way from a to b.
constexpr Vec3 lerp(Vec3 a, Vec3 b, float t)
{
    return a + (b - a) * t;
}

// ---- Quat -------------------------------------------------------------------------------------
// A rotation (unit quaternion); the default is no rotation.
struct Quat
{
    float x = 0;
    float y = 0;
    float z = 0;
    float w = 1;
    constexpr Quat() = default;
    constexpr Quat(float x_value, float y_value, float z_value, float w_value)
        : x(x_value), y(y_value), z(z_value), w(w_value)
    {}
    constexpr Quat(GamicQuat value) : x(value.x), y(value.y), z(value.z), w(value.w) {}
    constexpr operator GamicQuat() const { return {x, y, z, w}; }
    // This rotation after `other` (other is applied first).
    constexpr Quat operator*(Quat other) const
    {
        return {w * other.x + x * other.w + y * other.z - z * other.y,
                w * other.y - x * other.z + y * other.w + z * other.x,
                w * other.z + x * other.y - y * other.x + z * other.w,
                w * other.w - x * other.x - y * other.y - z * other.z};
    }
};

// A rotation of `radians` around axis (any length; right-handed: counterclockwise looking down the axis).
inline Quat quat_axis_angle(Vec3 axis, float radians)
{
    const Vec3 unit = normalize_or_zero(axis);
    const float half_sin = std::sin(radians * 0.5f);
    return {unit.x * half_sin, unit.y * half_sin, unit.z * half_sin, std::cos(radians * 0.5f)};
}

// Euler angles in radians, applied yaw (Y) * pitch (X) * roll (Z).
inline Quat quat_euler(float pitch, float yaw, float roll)
{
    return quat_axis_angle({0, 1, 0}, yaw) * quat_axis_angle({1, 0, 0}, pitch) *
           quat_axis_angle({0, 0, 1}, roll);
}

// The quaternion scaled to length 1 (a valid rotation); a zero one becomes no rotation.
inline Quat normalize(Quat rotation)
{
    const float size = std::sqrt(rotation.x * rotation.x + rotation.y * rotation.y + rotation.z * rotation.z +
                                 rotation.w * rotation.w);
    if (size <= 1e-9f)
    {
        return Quat{};
    }
    return {rotation.x / size, rotation.y / size, rotation.z / size, rotation.w / size};
}

// The vector rotated by a unit quaternion.
inline Vec3 rotate(Quat rotation, Vec3 vector)
{
    const Vec3 axis{rotation.x, rotation.y, rotation.z};
    const Vec3 twice_cross = cross(axis, vector) * 2.0f;
    return vector + twice_cross * rotation.w + cross(axis, twice_cross);
}

// The rotation a fraction t (0..1) of the way from a to b, along the shorter way round (normalized lerp:
// cheap, and close to slerp for the small steps of animation and interpolation).
inline Quat nlerp(Quat a, Quat b, float t)
{
    const float alignment = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    const float sign = alignment < 0 ? -1.0f : 1.0f;
    return normalize({lerpf(a.x, b.x * sign, t), lerpf(a.y, b.y * sign, t), lerpf(a.z, b.z * sign, t),
                      lerpf(a.w, b.w * sign, t)});
}

// ---- Mat4 (column-major: m[col*4 + row]) ------------------------------------------------------
// A 4x4 transform; the default is the identity.
struct Mat4
{
    float m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    float& at(int row, int col) { return m[col * 4 + row]; }
    float at(int row, int col) const { return m[col * 4 + row]; }
};

// The matrix product: b's transform, then a's.
inline Mat4 operator*(const Mat4& a, const Mat4& b)
{
    Mat4 result;
    for (int col = 0; col < 4; ++col)
    {
        for (int row = 0; row < 4; ++row)
        {
            float sum = 0;
            for (int i = 0; i < 4; ++i)
            {
                sum += a.at(row, i) * b.at(i, col);
            }
            result.at(row, col) = sum;
        }
    }
    return result;
}

// A point (w = 1) transformed by the matrix, divided by w for a projection.
inline Vec3 transform_point(const Mat4& matrix, Vec3 point)
{
    const float x =
        matrix.at(0, 0) * point.x + matrix.at(0, 1) * point.y + matrix.at(0, 2) * point.z + matrix.at(0, 3);
    const float y =
        matrix.at(1, 0) * point.x + matrix.at(1, 1) * point.y + matrix.at(1, 2) * point.z + matrix.at(1, 3);
    const float z =
        matrix.at(2, 0) * point.x + matrix.at(2, 1) * point.y + matrix.at(2, 2) * point.z + matrix.at(2, 3);
    const float w =
        matrix.at(3, 0) * point.x + matrix.at(3, 1) * point.y + matrix.at(3, 2) * point.z + matrix.at(3, 3);
    return w != 0 && w != 1 ? Vec3{x / w, y / w, z / w} : Vec3{x, y, z};
}

// A direction (w = 0) transformed by the matrix: rotation and scale only, no translation.
inline Vec3 transform_dir(const Mat4& matrix, Vec3 direction)
{
    return {matrix.at(0, 0) * direction.x + matrix.at(0, 1) * direction.y + matrix.at(0, 2) * direction.z,
            matrix.at(1, 0) * direction.x + matrix.at(1, 1) * direction.y + matrix.at(1, 2) * direction.z,
            matrix.at(2, 0) * direction.x + matrix.at(2, 1) * direction.y + matrix.at(2, 2) * direction.z};
}

// Translation * rotation * scale: the model matrix of a Transform.
inline Mat4 mat4_trs(Vec3 translation, Quat rotation, Vec3 scale)
{
    // Products of the quaternion's components (the standard quaternion-to-matrix terms).
    const float qxx = rotation.x * rotation.x;
    const float qyy = rotation.y * rotation.y;
    const float qzz = rotation.z * rotation.z;
    const float qxy = rotation.x * rotation.y;
    const float qxz = rotation.x * rotation.z;
    const float qyz = rotation.y * rotation.z;
    const float qwx = rotation.w * rotation.x;
    const float qwy = rotation.w * rotation.y;
    const float qwz = rotation.w * rotation.z;
    Mat4 result;
    result.at(0, 0) = (1 - 2 * (qyy + qzz)) * scale.x;
    result.at(0, 1) = 2 * (qxy - qwz) * scale.y;
    result.at(0, 2) = 2 * (qxz + qwy) * scale.z;
    result.at(1, 0) = 2 * (qxy + qwz) * scale.x;
    result.at(1, 1) = (1 - 2 * (qxx + qzz)) * scale.y;
    result.at(1, 2) = 2 * (qyz - qwx) * scale.z;
    result.at(2, 0) = 2 * (qxz - qwy) * scale.x;
    result.at(2, 1) = 2 * (qyz + qwx) * scale.y;
    result.at(2, 2) = (1 - 2 * (qxx + qyy)) * scale.z;
    result.at(0, 3) = translation.x;
    result.at(1, 3) = translation.y;
    result.at(2, 3) = translation.z;
    return result;
}

// A perspective projection to clip depth 0..1. fov_y_rad: the vertical field of view; aspect: width / height;
// znear, zfar: the distances of the near and far planes.
inline Mat4 mat4_perspective(float fov_y_rad, float aspect, float znear, float zfar)
{
    Mat4 result{};
    for (float& value : result.m)
    {
        value = 0;
    }
    const float focal = 1.0f / std::tan(fov_y_rad * 0.5f);
    result.at(0, 0) = focal / aspect;
    result.at(1, 1) = focal;
    result.at(2, 2) = zfar / (znear - zfar);
    result.at(2, 3) = znear * zfar / (znear - zfar);
    result.at(3, 2) = -1;
    return result;
}

// An orthographic projection of the box left..right, bottom..top, znear..zfar (view space) to clip space.
inline Mat4 mat4_ortho(float left, float right, float bottom, float top, float znear, float zfar)
{
    Mat4 result;
    result.at(0, 0) = 2 / (right - left);
    result.at(1, 1) = 2 / (top - bottom);
    result.at(2, 2) = 1 / (znear - zfar);
    result.at(0, 3) = -(right + left) / (right - left);
    result.at(1, 3) = -(top + bottom) / (top - bottom);
    result.at(2, 3) = znear / (znear - zfar);
    return result;
}

// The view matrix of a camera at eye looking at target; up: roughly which way is up on screen.
inline Mat4 mat4_look_at(Vec3 eye, Vec3 target, Vec3 up)
{
    const Vec3 forward = normalize_or_zero(target - eye);
    Vec3 right = normalize_or_zero(cross(forward, up));
    if (dot(right, right) < 1e-6f)
    {
        right = normalize_or_zero(cross(forward, Vec3{1, 0, 0})); // looking straight along up
    }
    const Vec3 camera_up = cross(right, forward);
    Mat4 result;
    result.at(0, 0) = right.x;
    result.at(0, 1) = right.y;
    result.at(0, 2) = right.z;
    result.at(0, 3) = -dot(right, eye);
    result.at(1, 0) = camera_up.x;
    result.at(1, 1) = camera_up.y;
    result.at(1, 2) = camera_up.z;
    result.at(1, 3) = -dot(camera_up, eye);
    result.at(2, 0) = -forward.x;
    result.at(2, 1) = -forward.y;
    result.at(2, 2) = -forward.z;
    result.at(2, 3) = dot(forward, eye);
    return result;
}

// The view matrix of a camera with this position and rotation (the inverse of its rigid transform).
inline Mat4 mat4_view_from_transform(Vec3 position, Quat rotation)
{
    const Vec3 forward = rotate(rotation, {0, 0, -1});
    const Vec3 up = rotate(rotation, {0, 1, 0});
    return mat4_look_at(position, position + forward, up);
}

} // namespace gamic
