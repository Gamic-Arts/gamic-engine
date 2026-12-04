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

// A triangle mesh being built: vertices, and three indices per triangle (counter-clockwise = front).
struct Mesh
{
    std::vector<GamicVertex> vertices;
    std::vector<uint32_t> indices;

    // Adds a vertex; returns its index.
    uint32_t add(Vec3 position, Vec3 normal, Vec2 uv)
    {
        vertices.push_back({position, normal, uv});
        return static_cast<uint32_t>(vertices.size() - 1);
    }
    // Adds a triangle of three existing vertices.
    void tri(uint32_t a, uint32_t b, uint32_t c) { indices.insert(indices.end(), {a, b, c}); }
    // Adds a triangle with its own vertices and flat normal (faceted look).
    void flat_tri(Vec3 a, Vec3 b, Vec3 c)
    {
        const Vec3 normal = normalize_or_zero(cross(b - a, c - a));
        tri(add(a, normal, {0, 0}), add(b, normal, {1, 0}), add(c, normal, {0.5f, 1}));
    }
};

namespace detail {

// The fraction i / count, as a float.
inline float fraction(int i, int count)
{
    return static_cast<float>(i) / static_cast<float>(count);
}

} // namespace detail

// The side of a cylinder along +Y: radius, from y = bottom to y = top (u around, v along). Open ends.
inline Mesh cylinder(float radius = 1, float bottom = 0, float top = 1, int segments = 12)
{
    Mesh mesh;
    for (int i = 0; i <= segments; ++i)
    {
        const float u = detail::fraction(i, segments);
        const float angle = u * 2 * kPi;
        const Vec3 normal{std::cos(angle), 0, std::sin(angle)};
        mesh.add(Vec3{normal.x * radius, bottom, normal.z * radius}, normal, {u, 0});
        mesh.add(Vec3{normal.x * radius, top, normal.z * radius}, normal, {u, 1});
    }
    for (int i = 0; i < segments; ++i)
    {
        const auto first = static_cast<uint32_t>(i * 2);
        mesh.tri(first, first + 1, first + 2);
        mesh.tri(first + 1, first + 3, first + 2);
    }
    return mesh;
}

// A cone along +Y: base radius at y = 0, tip at y = height. Faceted, with a closed base.
inline Mesh cone(float radius = 0.5f, float height = 1, int segments = 12)
{
    Mesh mesh;
    for (int i = 0; i < segments; ++i)
    {
        const float start_angle = detail::fraction(i, segments) * 2 * kPi;
        const float end_angle = detail::fraction(i + 1, segments) * 2 * kPi;
        const Vec3 start{std::cos(start_angle) * radius, 0, std::sin(start_angle) * radius};
        const Vec3 end{std::cos(end_angle) * radius, 0, std::sin(end_angle) * radius};
        mesh.flat_tri(start, Vec3{0, height, 0}, end);
        mesh.flat_tri(end, Vec3{0, 0, 0}, start);
    }
    return mesh;
}

// A torus in the XY plane around +Z: ring_radius from the center to the tube's middle, tube_radius the
// tube's. `arc` < 2*pi makes a partial ring starting at +X going counter-clockwise (pi = an arch over +Y).
inline Mesh torus(float ring_radius = 1, float tube_radius = 0.25f, int segments = 32, int sides = 8,
                  float arc = 2 * kPi)
{
    Mesh mesh;
    for (int i = 0; i <= segments; ++i)
    {
        const float u = detail::fraction(i, segments);
        const float ring_angle = u * arc;
        const Vec3 center{std::cos(ring_angle) * ring_radius, std::sin(ring_angle) * ring_radius, 0};
        const Vec3 outward{std::cos(ring_angle), std::sin(ring_angle), 0};
        for (int j = 0; j <= sides; ++j)
        {
            const float v = detail::fraction(j, sides);
            const float tube_angle = v * 2 * kPi;
            const Vec3 normal = outward * std::cos(tube_angle) + Vec3{0, 0, 1} * std::sin(tube_angle);
            mesh.add(center + normal * tube_radius, normal, {u, v});
        }
    }
    const auto ring = static_cast<uint32_t>(sides + 1);
    for (int i = 0; i < segments; ++i)
    {
        for (int j = 0; j < sides; ++j)
        {
            const auto here = static_cast<uint32_t>(i) * ring + static_cast<uint32_t>(j);
            const auto next = here + ring;
            mesh.tri(here, next, here + 1);
            mesh.tri(here + 1, next, next + 1);
        }
    }
    return mesh;
}

// A UV sphere: `segments` around, `rings` from pole to pole.
inline Mesh sphere(float radius = 0.5f, int segments = 24, int rings = 12)
{
    Mesh mesh;
    for (int ring = 0; ring <= rings; ++ring)
    {
        const float v = detail::fraction(ring, rings);
        const float polar = v * kPi;
        for (int segment = 0; segment <= segments; ++segment)
        {
            const float u = detail::fraction(segment, segments);
            const float azimuth = u * 2 * kPi;
            const Vec3 normal{std::sin(polar) * std::cos(azimuth), std::cos(polar),
                              std::sin(polar) * std::sin(azimuth)};
            mesh.add(normal * radius, normal, {u, v});
        }
    }
    const auto row = static_cast<uint32_t>(segments + 1);
    for (int ring = 0; ring < rings; ++ring)
    {
        for (int segment = 0; segment < segments; ++segment)
        {
            const auto here = static_cast<uint32_t>(ring) * row + static_cast<uint32_t>(segment);
            const auto below = here + row;
            mesh.tri(here, here + 1, below);
            mesh.tri(here + 1, below + 1, below);
        }
    }
    return mesh;
}

// An axis-aligned box with these half extents (flat faces).
inline Mesh box(Vec3 half_extents = {0.5f, 0.5f, 0.5f})
{
    Mesh mesh;
    const Vec3 axes[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    for (int axis = 0; axis < 3; ++axis)
    {
        for (float side : {-1.0f, 1.0f})
        {
            // A face: its normal along this axis, its edges along the other two.
            const Vec3 normal = axes[axis] * side;
            const Vec3 half_u = axes[(axis + 1) % 3] * half_extents;
            const Vec3 half_v = axes[(axis + 2) % 3] * half_extents;
            const Vec3 center = normal * half_extents;
            const uint32_t corner0 = mesh.add(center - half_u - half_v, normal, {0, 0});
            const uint32_t corner1 = mesh.add(center + half_u - half_v, normal, {1, 0});
            const uint32_t corner2 = mesh.add(center + half_u + half_v, normal, {1, 1});
            const uint32_t corner3 = mesh.add(center - half_u + half_v, normal, {0, 1});
            if (side > 0)
            {
                mesh.tri(corner0, corner1, corner2);
                mesh.tri(corner0, corner2, corner3);
            }
            else
            {
                mesh.tri(corner0, corner2, corner1);
                mesh.tri(corner0, corner3, corner2);
            }
        }
    }
    return mesh;
}

// An octahedron with its corners at this distance from the center (faceted).
inline Mesh octahedron(float radius = 0.5f)
{
    Mesh mesh;
    const Vec3 corners[6] = {{radius, 0, 0},  {-radius, 0, 0}, {0, radius, 0},
                             {0, -radius, 0}, {0, 0, radius},  {0, 0, -radius}};
    const int faces[8][3] = {{0, 2, 4}, {4, 2, 1}, {1, 2, 5}, {5, 2, 0},
                             {4, 3, 0}, {1, 3, 4}, {5, 3, 1}, {0, 3, 5}};
    for (const auto& face : faces)
    {
        mesh.flat_tri(corners[face[0]], corners[face[1]], corners[face[2]]);
    }
    return mesh;
}

// A tetrahedron with its corners at this distance from the center (faceted).
inline Mesh tetrahedron(float radius = 0.5f)
{
    Mesh mesh;
    const float coord = radius / std::sqrt(3.0f); // the corners are alternate corners of a cube
    const Vec3 corners[4] = {
        {coord, coord, coord}, {-coord, -coord, coord}, {-coord, coord, -coord}, {coord, -coord, -coord}};
    mesh.flat_tri(corners[0], corners[1], corners[2]);
    mesh.flat_tri(corners[0], corners[3], corners[1]);
    mesh.flat_tri(corners[0], corners[2], corners[3]);
    mesh.flat_tri(corners[1], corners[3], corners[2]);
    return mesh;
}

// An icosahedron with its corners at this distance from the center (faceted).
inline Mesh icosahedron(float radius = 0.5f)
{
    Mesh mesh;
    // The corners lie on three golden rectangles (sides 1 and phi), scaled to the radius.
    const float phi = (1 + std::sqrt(5.0f)) / 2;
    const float scale = radius / std::sqrt(1 + phi * phi);
    const Vec3 corners[12] = {{-1, phi, 0}, {1, phi, 0}, {-1, -phi, 0}, {1, -phi, 0},
                              {0, -1, phi}, {0, 1, phi}, {0, -1, -phi}, {0, 1, -phi},
                              {phi, 0, -1}, {phi, 0, 1}, {-phi, 0, -1}, {-phi, 0, 1}};
    const int faces[20][3] = {{0, 11, 5}, {0, 5, 1},  {0, 1, 7},   {0, 7, 10}, {0, 10, 11},
                              {1, 5, 9},  {5, 11, 4}, {11, 10, 2}, {10, 7, 6}, {7, 1, 8},
                              {3, 9, 4},  {3, 4, 2},  {3, 2, 6},   {3, 6, 8},  {3, 8, 9},
                              {4, 9, 5},  {2, 4, 11}, {6, 2, 10},  {8, 6, 7},  {9, 8, 1}};
    for (const auto& face : faces)
    {
        mesh.flat_tri(corners[face[0]] * scale, corners[face[1]] * scale, corners[face[2]] * scale);
    }
    return mesh;
}

// Appends `part` to `mesh`, moved by transform (merging builders, e.g. a core + spikes).
inline void append(Mesh& mesh, const Mesh& part, const Mat4& transform = Mat4{})
{
    const auto base = static_cast<uint32_t>(mesh.vertices.size());
    for (GamicVertex vertex : part.vertices)
    {
        const Vec3 position = transform_point(transform, vertex.position);
        const Vec3 normal = normalize_or_zero(transform_dir(transform, vertex.normal));
        mesh.vertices.push_back({position, normal, vertex.uv});
    }
    for (uint32_t index : part.indices)
    {
        mesh.indices.push_back(base + index);
    }
}

} // namespace gamic::meshes
