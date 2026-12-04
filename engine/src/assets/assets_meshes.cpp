// Mesh geometry the registry loads: the builtin shapes and static glTF meshes (skinned ones: skeleton.cpp).
#include "assets/assets.h"

#include <cgltf.h>

#include <algorithm>
#include <cmath>

namespace gamic {
namespace {

constexpr int kSphereSegments = 32; // around the Y axis
constexpr int kSphereRings = 16;    // pole to pole; even, so the equator ring can be duplicated for capsules

// Adds a quad with corners origin, origin + side, origin + side + up, origin + up, all facing normal.
void add_quad(MeshData& mesh, Vec3 origin, Vec3 side, Vec3 up, Vec3 normal)
{
    const auto base = static_cast<uint32_t>(mesh.vertices.size());
    const Vec3 corners[4] = {origin, origin + side, origin + side + up, origin + up};
    const float uvs[4][2] = {{0, 1}, {1, 1}, {1, 0}, {0, 0}};
    for (int i = 0; i < 4; ++i)
    {
        mesh.vertices.push_back(
            {corners[i].x, corners[i].y, corners[i].z, normal.x, normal.y, normal.z, uvs[i][0], uvs[i][1]});
    }
    for (uint32_t corner : {0u, 1u, 2u, 0u, 2u, 3u})
    {
        mesh.indices.push_back(base + corner);
    }
}

// Latitude/longitude sphere; for a capsule the two hemispheres are pushed apart by half_height.
void make_rounded(MeshData& mesh, float radius, float half_height)
{
    const bool capsule = half_height > 0;
    const int rows = kSphereRings + (capsule ? 1 : 0); // a capsule repeats the equator ring
    for (int row = 0; row <= rows; ++row)
    {
        const int ring = capsule && row > kSphereRings / 2 ? row - 1 : row;
        const float theta = static_cast<float>(ring) / static_cast<float>(kSphereRings) * kPi;
        float offset = 0.0f;
        if (capsule)
        {
            offset = row <= kSphereRings / 2 ? half_height : -half_height;
        }
        for (int segment = 0; segment <= kSphereSegments; ++segment)
        {
            const float phi = static_cast<float>(segment) / static_cast<float>(kSphereSegments) * 2 * kPi;
            const Vec3 normal{std::sin(theta) * std::cos(phi), std::cos(theta),
                              std::sin(theta) * std::sin(phi)};
            const Vec3 pos = normal * radius + Vec3{0, offset, 0};
            const float v = 0.5f - pos.y / (2 * (radius + half_height));
            mesh.vertices.push_back({pos.x, pos.y, pos.z, normal.x, normal.y, normal.z,
                                     static_cast<float>(segment) / kSphereSegments, v});
        }
    }
    for (int row = 0; row < rows; ++row)
    {
        for (int segment = 0; segment < kSphereSegments; ++segment)
        {
            const auto top = static_cast<uint32_t>(row * (kSphereSegments + 1) + segment);
            const uint32_t bottom = top + kSphereSegments + 1;
            for (uint32_t index : {top, top + 1, bottom, top + 1, bottom + 1, bottom})
            {
                mesh.indices.push_back(index);
            }
        }
    }
}

// Gives every triangle its own three vertices with the face normal (for meshes that come without normals).
void compute_flat_normals(MeshData& mesh)
{
    MeshData out;
    for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3)
    {
        const MeshVertex& first = mesh.vertices[mesh.indices[i]];
        const MeshVertex& second = mesh.vertices[mesh.indices[i + 1]];
        const MeshVertex& third = mesh.vertices[mesh.indices[i + 2]];
        const Vec3 normal =
            normalize_or_zero(cross(Vec3{second.px - first.px, second.py - first.py, second.pz - first.pz},
                                    Vec3{third.px - first.px, third.py - first.py, third.pz - first.pz}));
        for (const MeshVertex* corner : {&first, &second, &third})
        {
            MeshVertex vertex = *corner;
            vertex.nx = normal.x;
            vertex.ny = normal.y;
            vertex.nz = normal.z;
            out.indices.push_back(static_cast<uint32_t>(out.vertices.size()));
            out.vertices.push_back(vertex);
        }
    }
    mesh = std::move(out);
}

// The vertex data a triangle primitive provides.
struct PrimitiveAttributes
{
    const cgltf_accessor* position = nullptr;
    const cgltf_accessor* normal = nullptr;
    const cgltf_accessor* uv = nullptr;
    const cgltf_accessor* color = nullptr;
};

PrimitiveAttributes find_attributes(const cgltf_primitive& primitive)
{
    PrimitiveAttributes found;
    for (cgltf_size i = 0; i < primitive.attributes_count; ++i)
    {
        const cgltf_attribute& attribute = primitive.attributes[i];
        if (attribute.type == cgltf_attribute_type_color && attribute.index == 0)
        {
            found.color = attribute.data;
        }
        if (attribute.type == cgltf_attribute_type_position)
        {
            found.position = attribute.data;
        }
        else if (attribute.type == cgltf_attribute_type_normal)
        {
            found.normal = attribute.data;
        }
        else if (attribute.type == cgltf_attribute_type_texcoord && attribute.index == 0)
        {
            found.uv = attribute.data;
        }
    }
    return found;
}

MeshVertex read_vertex(const PrimitiveAttributes& attributes, cgltf_size index, const Mat4& world)
{
    float pos[3] = {0, 0, 0};
    float normal[3] = {0, 1, 0};
    float uv[2] = {0, 0};
    cgltf_accessor_read_float(attributes.position, index, pos, 3);
    if (attributes.normal)
    {
        cgltf_accessor_read_float(attributes.normal, index, normal, 3);
    }
    if (attributes.uv)
    {
        cgltf_accessor_read_float(attributes.uv, index, uv, 2);
    }
    const Vec3 world_pos = transform_point(world, {pos[0], pos[1], pos[2]});
    // normals go through the node's rotation and scale only (the upper 3x3)
    const Vec3 world_normal = normalize_or_zero(
        Vec3{world.at(0, 0) * normal[0] + world.at(0, 1) * normal[1] + world.at(0, 2) * normal[2],
             world.at(1, 0) * normal[0] + world.at(1, 1) * normal[1] + world.at(1, 2) * normal[2],
             world.at(2, 0) * normal[0] + world.at(2, 1) * normal[1] + world.at(2, 2) * normal[2]});
    MeshVertex vertex{world_pos.x,    world_pos.y,    world_pos.z, world_normal.x,
                      world_normal.y, world_normal.z, uv[0],       uv[1]};
    if (attributes.color)
    {
        float rgba[4] = {1, 1, 1, 1};
        cgltf_accessor_read_float(attributes.color, index, rgba,
                                  attributes.color->type == cgltf_type_vec3 ? 3 : 4);
        for (int k = 0; k < 4; ++k)
        {
            vertex.rgba[k] = static_cast<uint8_t>(std::clamp(rgba[k], 0.0f, 1.0f) * 255.0f + 0.5f);
        }
    }
    return vertex;
}

// Appends a triangle primitive in world space. False if it has no positions (skipped).
bool append_primitive(const cgltf_primitive& primitive, const Mat4& world, MeshData& out, bool& lacks_normals)
{
    const PrimitiveAttributes attributes = find_attributes(primitive);
    if (!attributes.position)
    {
        return false;
    }
    lacks_normals = lacks_normals || !attributes.normal;
    const auto base = static_cast<uint32_t>(out.vertices.size());
    for (cgltf_size i = 0; i < attributes.position->count; ++i)
    {
        out.vertices.push_back(read_vertex(attributes, i, world));
    }
    if (primitive.indices)
    {
        for (cgltf_size i = 0; i < primitive.indices->count; ++i)
        {
            out.indices.push_back(base +
                                  static_cast<uint32_t>(cgltf_accessor_read_index(primitive.indices, i)));
        }
    }
    else
    {
        for (cgltf_size i = 0; i < attributes.position->count; ++i)
        {
            out.indices.push_back(base + static_cast<uint32_t>(i));
        }
    }
    return true;
}

bool fail(std::string* error, const std::string& message)
{
    if (error)
    {
        *error = message;
    }
    return false;
}

} // namespace

bool Assets::builtin_mesh(const std::string& name, MeshData& out)
{
    out = {};
    if (name == "cube")
    {
        const float half = 0.5f;
        add_quad(out, {-half, -half, half}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1});   // +Z
        add_quad(out, {half, -half, -half}, {-1, 0, 0}, {0, 1, 0}, {0, 0, -1}); // -Z
        add_quad(out, {half, -half, half}, {0, 0, -1}, {0, 1, 0}, {1, 0, 0});   // +X
        add_quad(out, {-half, -half, -half}, {0, 0, 1}, {0, 1, 0}, {-1, 0, 0}); // -X
        add_quad(out, {-half, half, half}, {1, 0, 0}, {0, 0, -1}, {0, 1, 0});   // +Y
        add_quad(out, {-half, -half, -half}, {1, 0, 0}, {0, 0, 1}, {0, -1, 0}); // -Y
        return true;
    }
    if (name == "plane")
    {
        add_quad(out, {-0.5f, 0, 0.5f}, {1, 0, 0}, {0, 0, -1}, {0, 1, 0});
        return true;
    }
    if (name == "sphere")
    {
        make_rounded(out, 0.5f, 0.0f);
        return true;
    }
    if (name == "capsule")
    {
        make_rounded(out, 0.5f, 0.5f);
        return true;
    }
    return false;
}

bool Assets::load_gltf(const std::string& path, MeshData& out, std::string* error)
{
    out = {};
    cgltf_options options{};
    cgltf_data* data = nullptr;
    if (cgltf_parse_file(&options, path.c_str(), &data) != cgltf_result_success)
    {
        return fail(error, "cannot parse glTF " + path);
    }
    if (cgltf_load_buffers(&options, data, path.c_str()) != cgltf_result_success)
    {
        cgltf_free(data);
        return fail(error, "cannot load glTF buffers for " + path);
    }
    bool lacks_normals = false;
    for (cgltf_size node_index = 0; node_index < data->nodes_count; ++node_index)
    {
        const cgltf_node& node = data->nodes[node_index];
        if (!node.mesh)
        {
            continue;
        }
        Mat4 world;
        cgltf_node_transform_world(&node, world.m);
        for (cgltf_size i = 0; i < node.mesh->primitives_count; ++i)
        {
            const cgltf_primitive& primitive = node.mesh->primitives[i];
            if (primitive.type == cgltf_primitive_type_triangles)
            {
                append_primitive(primitive, world, out, lacks_normals);
            }
        }
    }
    cgltf_free(data);
    if (out.vertices.empty())
    {
        return fail(error, "glTF " + path + " contains no triangle meshes");
    }
    if (lacks_normals)
    {
        compute_flat_normals(out);
    }
    return true;
}

} // namespace gamic
