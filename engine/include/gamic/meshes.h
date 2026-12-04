// meshes.h — procedural mesh builders for create_mesh (header-only, game side).
//
//   auto torus = gamic::meshes::torus(7.0f, 0.22f, 48, 8, gamic::kPi);   // a half ring
//   g.create_mesh("gate", torus);
//
// All builders return {vertices, indices} with normals and UVs. Shapes are centered on the origin
// unless stated otherwise.
#pragma once

#include <gamic/game_api.h>
#include <gamic/math.h>

#include <cmath>
#include <cstdint>
#include <vector>

namespace gamic::meshes {

struct Mesh
{
    std::vector<GamicVertex> vertices;
    std::vector<uint32_t> indices;

    uint32_t add(Vec3 p, Vec3 n, Vec2 uv)
    {
        vertices.push_back({p, n, uv});
        return static_cast<uint32_t>(vertices.size() - 1);
    }
    void tri(uint32_t a, uint32_t b, uint32_t c) { indices.insert(indices.end(), {a, b, c}); }
    // A triangle with its own flat normal (faceted look).
    void flat_tri(Vec3 a, Vec3 b, Vec3 c)
    {
        const Vec3 n = normalize_or_zero(cross(b - a, c - a));
        tri(add(a, n, {0, 0}), add(b, n, {1, 0}), add(c, n, {0.5f, 1}));
    }
};

// Side of a cylinder along +Y: radius r, from y = y0 to y = y1 (u around, v along). Open ends.
inline Mesh cylinder(float r = 1, float y0 = 0, float y1 = 1, int segments = 12)
{
    Mesh m;
    for (int i = 0; i <= segments; ++i)
    {
        const float a = static_cast<float>(i) / static_cast<float>(segments) * 2 * kPi;
        const Vec3 n{std::cos(a), 0, std::sin(a)};
        const float u = static_cast<float>(i) / static_cast<float>(segments);
        m.add(Vec3{n.x * r, y0, n.z * r}, n, {u, 0});
        m.add(Vec3{n.x * r, y1, n.z * r}, n, {u, 1});
    }
    for (int i = 0; i < segments; ++i)
    {
        const auto b = static_cast<uint32_t>(i * 2);
        m.tri(b, b + 1, b + 2);
        m.tri(b + 1, b + 3, b + 2);
    }
    return m;
}

// Cone along +Y: base radius r at y = 0, tip at y = h.
inline Mesh cone(float r = 0.5f, float h = 1, int segments = 12)
{
    Mesh m;
    for (int i = 0; i < segments; ++i)
    {
        const float a0 = static_cast<float>(i) / static_cast<float>(segments) * 2 * kPi,
                    a1 = static_cast<float>(i + 1) / static_cast<float>(segments) * 2 * kPi;
        const Vec3 p0{std::cos(a0) * r, 0, std::sin(a0) * r};
        const Vec3 p1{std::cos(a1) * r, 0, std::sin(a1) * r};
        m.flat_tri(p0, Vec3{0, h, 0}, p1);
        m.flat_tri(p1, Vec3{0, 0, 0}, p0);
    }
    return m;
}

// Torus in the XY plane around +Z: major radius R, tube radius r; `arc` < 2*pi makes a partial ring
// starting at +X going counter-clockwise (pi = an arch over +Y).
inline Mesh torus(float R = 1, float r = 0.25f, int segments = 32, int sides = 8, float arc = 2 * kPi)
{
    Mesh m;
    for (int i = 0; i <= segments; ++i)
    {
        const float u = static_cast<float>(i) / static_cast<float>(segments);
        const float a = u * arc;
        const Vec3 c{std::cos(a) * R, std::sin(a) * R, 0};
        const Vec3 out{std::cos(a), std::sin(a), 0};
        for (int j = 0; j <= sides; ++j)
        {
            const float v = static_cast<float>(j) / static_cast<float>(sides);
            const float b = v * 2 * kPi;
            const Vec3 n = out * std::cos(b) + Vec3{0, 0, 1} * std::sin(b);
            m.add(c + n * r, n, {u, v});
        }
    }
    const auto ring = static_cast<uint32_t>(sides + 1);
    for (int i = 0; i < segments; ++i)
    {
        for (int j = 0; j < sides; ++j)
        {
            const auto a = static_cast<uint32_t>(i) * ring + static_cast<uint32_t>(j);
            const auto b = a + ring;
            m.tri(a, b, a + 1);
            m.tri(a + 1, b, b + 1);
        }
    }
    return m;
}

// UV sphere of radius r.
inline Mesh sphere(float r = 0.5f, int segments = 24, int rings = 12)
{
    Mesh m;
    for (int y = 0; y <= rings; ++y)
    {
        const float v = static_cast<float>(y) / static_cast<float>(rings);
        const float th = v * kPi;
        for (int x = 0; x <= segments; ++x)
        {
            const float u = static_cast<float>(x) / static_cast<float>(segments);
            const float ph = u * 2 * kPi;
            const Vec3 n{std::sin(th) * std::cos(ph), std::cos(th), std::sin(th) * std::sin(ph)};
            m.add(n * r, n, {u, v});
        }
    }
    const auto row = static_cast<uint32_t>(segments + 1);
    for (int y = 0; y < rings; ++y)
    {
        for (int x = 0; x < segments; ++x)
        {
            const auto a = static_cast<uint32_t>(y) * row + static_cast<uint32_t>(x);
            const auto b = a + row;
            m.tri(a, a + 1, b);
            m.tri(a + 1, b + 1, b);
        }
    }
    return m;
}

// Axis-aligned box with half extents h (flat faces).
inline Mesh box(Vec3 h = {0.5f, 0.5f, 0.5f})
{
    Mesh m;
    const Vec3 axes[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    for (int a = 0; a < 3; ++a)
    {
        for (float s : {-1.0f, 1.0f})
        {
            const Vec3 n = axes[a] * s;
            const Vec3 u = axes[(a + 1) % 3];
            const Vec3 v = axes[(a + 2) % 3];
            const Vec3 hu{u.x * h.x, u.y * h.y, u.z * h.z};
            const Vec3 hv{v.x * h.x, v.y * h.y, v.z * h.z};
            const Vec3 c{n.x * h.x, n.y * h.y, n.z * h.z};
            const uint32_t i0 = m.add(c - hu - hv, n, {0, 0}), i1 = m.add(c + hu - hv, n, {1, 0});
            const uint32_t i2 = m.add(c + hu + hv, n, {1, 1}), i3 = m.add(c - hu + hv, n, {0, 1});
            if (s > 0)
            {
                m.tri(i0, i1, i2), m.tri(i0, i2, i3);
            }
            else
            {
                m.tri(i0, i2, i1), m.tri(i0, i3, i2);
            }
        }
    }
    return m;
}

// Octahedron of radius r (faceted).
inline Mesh octahedron(float r = 0.5f)
{
    Mesh m;
    const Vec3 p[6] = {{r, 0, 0}, {-r, 0, 0}, {0, r, 0}, {0, -r, 0}, {0, 0, r}, {0, 0, -r}};
    const int f[8][3] = {{0, 2, 4}, {4, 2, 1}, {1, 2, 5}, {5, 2, 0},
                         {4, 3, 0}, {1, 3, 4}, {5, 3, 1}, {0, 3, 5}};
    for (auto& t : f)
    {
        m.flat_tri(p[t[0]], p[t[1]], p[t[2]]);
    }
    return m;
}

// Tetrahedron of radius r (faceted).
inline Mesh tetrahedron(float r = 0.5f)
{
    Mesh m;
    const float k = r / std::sqrt(3.0f);
    const Vec3 p[4] = {{k, k, k}, {-k, -k, k}, {-k, k, -k}, {k, -k, -k}};
    m.flat_tri(p[0], p[1], p[2]);
    m.flat_tri(p[0], p[3], p[1]);
    m.flat_tri(p[0], p[2], p[3]);
    m.flat_tri(p[1], p[3], p[2]);
    return m;
}

// Icosahedron of radius r (faceted).
inline Mesh icosahedron(float r = 0.5f)
{
    Mesh m;
    const float t = (1 + std::sqrt(5.0f)) / 2;
    const float s = r / std::sqrt(1 + t * t);
    const Vec3 p[12] = {{-1, t, 0},  {1, t, 0},  {-1, -t, 0}, {1, -t, 0}, {0, -1, t},  {0, 1, t},
                        {0, -1, -t}, {0, 1, -t}, {t, 0, -1},  {t, 0, 1},  {-t, 0, -1}, {-t, 0, 1}};
    const int f[20][3] = {{0, 11, 5},  {0, 5, 1},  {0, 1, 7},  {0, 7, 10}, {0, 10, 11}, {1, 5, 9}, {5, 11, 4},
                          {11, 10, 2}, {10, 7, 6}, {7, 1, 8},  {3, 9, 4},  {3, 4, 2},   {3, 2, 6}, {3, 6, 8},
                          {3, 8, 9},   {4, 9, 5},  {2, 4, 11}, {6, 2, 10}, {8, 6, 7},   {9, 8, 1}};
    for (auto& tr : f)
    {
        m.flat_tri(p[tr[0]] * s, p[tr[1]] * s, p[tr[2]] * s);
    }
    return m;
}

// Appends b to a (merging builders, e.g. a core + spikes).
inline void append(Mesh& a, const Mesh& b, const Mat4& transform = Mat4{})
{
    const auto base = static_cast<uint32_t>(a.vertices.size());
    for (GamicVertex v : b.vertices)
    {
        const Vec3 p = transform_point(transform, v.position);
        const Vec3 n = normalize_or_zero(transform_dir(transform, v.normal));
        a.vertices.push_back({p, n, v.uv});
    }
    for (uint32_t i : b.indices)
    {
        a.indices.push_back(base + i);
    }
}

} // namespace gamic::meshes
