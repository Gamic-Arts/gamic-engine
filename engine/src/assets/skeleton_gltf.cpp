// Loading a skinned glTF: the skin's joints (with spring settings from node extras), its animation clips, and
// the skinned geometry with morph targets (see skeleton.h).
#include "assets/skeleton.h"

#include <cgltf.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>

namespace gamic {
namespace {

bool fail(std::string* error, const std::string& message)
{
    if (error)
    {
        *error = message;
    }
    return false;
}

Mat4 mat_from(const float* values)
{
    Mat4 matrix;
    std::copy(values, values + 16, matrix.m);
    return matrix;
}

int joint_index(const cgltf_skin& skin, const cgltf_node* node)
{
    for (cgltf_size i = 0; i < skin.joints_count; ++i)
    {
        if (skin.joints[i] == node)
        {
            return static_cast<int>(i);
        }
    }
    return -1;
}

Joint read_joint(const cgltf_skin& skin, cgltf_size index)
{
    const cgltf_node* node = skin.joints[index];
    Joint joint;
    joint.name = node->name ? node->name : "joint" + std::to_string(index);
    joint.parent = node->parent ? joint_index(skin, node->parent) : -1;
    if (joint.parent < 0 && node->parent)
    {
        // a root joint under ordinary nodes: their transform becomes its base
        cgltf_node_transform_world(node->parent, joint.base.m);
    }
    if (node->has_translation)
    {
        joint.translation = {node->translation[0], node->translation[1], node->translation[2]};
    }
    if (node->has_rotation)
    {
        joint.rotation = {node->rotation[0], node->rotation[1], node->rotation[2], node->rotation[3]};
    }
    if (node->has_scale)
    {
        joint.scale = {node->scale[0], node->scale[1], node->scale[2]};
    }
    if (skin.inverse_bind_matrices)
    {
        float values[16];
        cgltf_accessor_read_float(skin.inverse_bind_matrices, index, values, 16);
        joint.inverse_bind = mat_from(values);
    }
    return joint;
}

// The joint's tail (first child) and its spring settings from node extras {"gamic_spring": {...}}.
bool read_spring(const cgltf_skin& skin, cgltf_size index, Skeleton& skeleton, const std::string& path,
                 std::string* error)
{
    const cgltf_node* node = skin.joints[index];
    Joint& joint = skeleton.joints[index];
    if (node->children_count > 0)
    {
        joint.child = joint_index(skin, node->children[0]);
    }
    const char* extras = node->extras.data;
    if (!extras || !std::strstr(extras, "gamic_spring"))
    {
        return true;
    }
    try
    {
        const auto settings = nlohmann::json::parse(extras).at("gamic_spring");
        joint.spring = true;
        skeleton.has_springs = true;
        joint.stiffness = settings.value("stiffness", 1.0f);
        joint.gravity = settings.value("gravity", 0.0f);
        joint.drag = settings.value("drag", 0.4f);
    }
    catch (const std::exception& exception)
    {
        return fail(error,
                    path + ": joint " + joint.name + ": bad gamic_spring extras (" + exception.what() + ")");
    }
    return true;
}

// Joint indices ordered by depth, so parents come before children.
std::vector<int> parent_first_order(const std::vector<Joint>& joints)
{
    std::vector<int> depth(joints.size(), 0);
    for (size_t i = 0; i < joints.size(); ++i)
    {
        for (int parent = joints[i].parent; parent >= 0; parent = joints[parent].parent)
        {
            ++depth[i];
        }
    }
    std::vector<int> order(joints.size());
    for (size_t i = 0; i < joints.size(); ++i)
    {
        order[i] = static_cast<int>(i);
    }
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return depth[a] < depth[b]; });
    return order;
}

AnimChannel::Path channel_path(cgltf_animation_path_type type)
{
    if (type == cgltf_animation_path_type_rotation)
    {
        return AnimChannel::Rotation;
    }
    return type == cgltf_animation_path_type_scale ? AnimChannel::Scale : AnimChannel::Translation;
}

AnimChannel::Interp channel_interpolation(cgltf_interpolation_type type)
{
    if (type == cgltf_interpolation_type_step)
    {
        return AnimChannel::Step;
    }
    return type == cgltf_interpolation_type_cubic_spline ? AnimChannel::Cubic : AnimChannel::Linear;
}

AnimChannel read_channel(const cgltf_animation_channel& source, int joint)
{
    AnimChannel channel;
    channel.joint = joint;
    channel.path = channel_path(source.target_path);
    channel.interp = channel_interpolation(source.sampler->interpolation);
    const cgltf_accessor* input = source.sampler->input;
    const cgltf_accessor* output = source.sampler->output;
    channel.times.resize(input->count);
    for (cgltf_size key = 0; key < input->count; ++key)
    {
        cgltf_accessor_read_float(input, key, &channel.times[key], 1);
    }
    const int width = channel.path == AnimChannel::Rotation ? 4 : 3;
    channel.values.resize(output->count * static_cast<size_t>(width));
    for (cgltf_size key = 0; key < output->count; ++key)
    {
        cgltf_accessor_read_float(output, key, &channel.values[key * width], width);
    }
    return channel;
}

// Every animation's channels that target the skin's joints (morph weight channels are skipped).
void read_clips(const cgltf_data& data, const cgltf_skin& skin, Skeleton& skeleton)
{
    for (cgltf_size i = 0; i < data.animations_count; ++i)
    {
        const cgltf_animation& animation = data.animations[i];
        AnimClip clip;
        clip.name = animation.name ? animation.name : "clip" + std::to_string(i);
        for (cgltf_size k = 0; k < animation.channels_count; ++k)
        {
            const cgltf_animation_channel& source = animation.channels[k];
            const int joint = joint_index(skin, source.target_node);
            if (joint < 0 || source.target_path == cgltf_animation_path_type_weights)
            {
                continue;
            }
            AnimChannel channel = read_channel(source, joint);
            if (!channel.times.empty())
            {
                clip.duration = std::max(clip.duration, channel.times.back());
            }
            clip.channels.push_back(std::move(channel));
        }
        skeleton.clips.push_back(std::move(clip));
    }
}

struct SkinAttributes
{
    const cgltf_accessor* position = nullptr;
    const cgltf_accessor* normal = nullptr;
    const cgltf_accessor* uv = nullptr;
    const cgltf_accessor* joints = nullptr;
    const cgltf_accessor* weights = nullptr;
    const cgltf_accessor* color = nullptr;
};

SkinAttributes find_attributes(const cgltf_primitive& primitive)
{
    SkinAttributes found;
    for (cgltf_size i = 0; i < primitive.attributes_count; ++i)
    {
        const cgltf_attribute& attribute = primitive.attributes[i];
        const bool first_set = attribute.index == 0;
        switch (attribute.type)
        {
        case cgltf_attribute_type_position:
            found.position = attribute.data;
            break;
        case cgltf_attribute_type_normal:
            found.normal = attribute.data;
            break;
        case cgltf_attribute_type_texcoord:
            found.uv = first_set ? attribute.data : found.uv;
            break;
        case cgltf_attribute_type_joints:
            found.joints = first_set ? attribute.data : found.joints;
            break;
        case cgltf_attribute_type_weights:
            found.weights = first_set ? attribute.data : found.weights;
            break;
        case cgltf_attribute_type_color:
            found.color = first_set ? attribute.data : found.color;
            break;
        default:
            break;
        }
    }
    return found;
}

SkinnedVertex read_vertex(const SkinAttributes& attributes, cgltf_size index)
{
    SkinnedVertex vertex{};
    float pos[3] = {0, 0, 0};
    float normal[3] = {0, 1, 0};
    float uv[2] = {0, 0};
    float weights[4] = {1, 0, 0, 0};
    cgltf_uint joints[4] = {0, 0, 0, 0};
    cgltf_accessor_read_float(attributes.position, index, pos, 3);
    if (attributes.normal)
    {
        cgltf_accessor_read_float(attributes.normal, index, normal, 3);
    }
    if (attributes.uv)
    {
        cgltf_accessor_read_float(attributes.uv, index, uv, 2);
    }
    cgltf_accessor_read_uint(attributes.joints, index, joints, 4);
    cgltf_accessor_read_float(attributes.weights, index, weights, 4);
    float rgba[4] = {1, 1, 1, 1};
    if (attributes.color)
    {
        cgltf_accessor_read_float(attributes.color, index, rgba,
                                  attributes.color->type == cgltf_type_vec3 ? 3 : 4);
    }
    const float weight_sum = weights[0] + weights[1] + weights[2] + weights[3];
    for (int k = 0; k < 4; ++k)
    {
        vertex.color[k] = static_cast<uint8_t>(std::lround(std::clamp(rgba[k], 0.0f, 1.0f) * 255.0f));
        vertex.joints[k] = static_cast<uint8_t>(std::min<cgltf_uint>(joints[k], kMaxJoints - 1));
        if (weight_sum > 0)
        {
            vertex.weights[k] = weights[k] / weight_sum;
        }
        else
        {
            vertex.weights[k] = k == 0 ? 1.0f : 0.0f; // no weights: all on the first joint
        }
    }
    vertex.px = pos[0];
    vertex.py = pos[1];
    vertex.pz = pos[2];
    vertex.nx = normal[0];
    vertex.ny = normal[1];
    vertex.nz = normal[2];
    vertex.u = uv[0];
    vertex.v = uv[1];
    return vertex;
}

// A primitive's morph target deltas, placed once every primitive's vertices are known.
struct MorphSource
{
    uint32_t base;
    uint32_t target;
    const cgltf_accessor* deltas;
};

void read_primitive(const cgltf_primitive& primitive, SkinnedMeshData& mesh, std::vector<MorphSource>& morphs)
{
    const SkinAttributes attributes = find_attributes(primitive);
    if (!attributes.position || !attributes.joints || !attributes.weights)
    {
        return;
    }
    const auto base = static_cast<uint32_t>(mesh.vertices.size());
    for (cgltf_size i = 0; i < attributes.position->count; ++i)
    {
        mesh.vertices.push_back(read_vertex(attributes, i));
    }
    for (cgltf_size target = 0;
         target < primitive.targets_count && target < static_cast<cgltf_size>(kMaxMorphs); ++target)
    {
        for (cgltf_size i = 0; i < primitive.targets[target].attributes_count; ++i)
        {
            const cgltf_attribute& attribute = primitive.targets[target].attributes[i];
            if (attribute.type != cgltf_attribute_type_position ||
                attribute.data->count != attributes.position->count)
            {
                continue;
            }
            morphs.push_back({base, static_cast<uint32_t>(target), attribute.data});
            mesh.morph_targets = std::max(mesh.morph_targets, static_cast<uint32_t>(target + 1));
        }
    }
    if (primitive.indices)
    {
        for (cgltf_size i = 0; i < primitive.indices->count; ++i)
        {
            mesh.indices.push_back(base +
                                   static_cast<uint32_t>(cgltf_accessor_read_index(primitive.indices, i)));
        }
    }
    else
    {
        for (cgltf_size i = 0; i < attributes.position->count; ++i)
        {
            mesh.indices.push_back(base + static_cast<uint32_t>(i));
        }
    }
}

// All triangle primitives of the skinned mesh, in mesh-node space, with their morph targets.
void read_geometry(const cgltf_mesh& source, SkinnedMeshData& mesh)
{
    mesh = {};
    std::vector<MorphSource> morphs;
    for (cgltf_size i = 0; i < source.primitives_count; ++i)
    {
        if (source.primitives[i].type == cgltf_primitive_type_triangles)
        {
            read_primitive(source.primitives[i], mesh, morphs);
        }
    }
    if (mesh.morph_targets == 0)
    {
        return;
    }
    const size_t vertex_count = mesh.vertices.size();
    mesh.morphs.assign(vertex_count * mesh.morph_targets, Vec3{});
    for (const MorphSource& morph : morphs)
    {
        for (cgltf_size i = 0; i < morph.deltas->count; ++i)
        {
            float delta[3] = {0, 0, 0};
            cgltf_accessor_read_float(morph.deltas, i, delta, 3);
            mesh.morphs[morph.target * vertex_count + morph.base + i] = {delta[0], delta[1], delta[2]};
        }
    }
}

} // namespace

bool load_gltf_skinned(const std::string& path, SkinnedMeshData& mesh, Skeleton& skeleton, bool* skinned,
                       std::string* error)
{
    *skinned = false;
    cgltf_options options{};
    cgltf_data* data = nullptr;
    if (cgltf_parse_file(&options, path.c_str(), &data) != cgltf_result_success)
    {
        return fail(error, "cannot parse glTF " + path);
    }
    const std::unique_ptr<cgltf_data, void (*)(cgltf_data*)> guard(data, cgltf_free);
    if (cgltf_load_buffers(&options, data, path.c_str()) != cgltf_result_success)
    {
        return fail(error, "cannot load glTF buffers for " + path);
    }
    const cgltf_node* mesh_node = nullptr;
    for (cgltf_size i = 0; i < data->nodes_count && !mesh_node; ++i)
    {
        if (data->nodes[i].mesh && data->nodes[i].skin)
        {
            mesh_node = &data->nodes[i];
        }
    }
    if (!mesh_node)
    {
        return true; // not skinned: the caller loads it as a static mesh
    }
    const cgltf_skin& skin = *mesh_node->skin;
    if (skin.joints_count > static_cast<cgltf_size>(kMaxJoints))
    {
        return fail(error, path + ": skin has " + std::to_string(skin.joints_count) + " joints (max " +
                               std::to_string(kMaxJoints) + ")");
    }
    skeleton = {};
    for (cgltf_size i = 0; i < skin.joints_count; ++i)
    {
        skeleton.joints.push_back(read_joint(skin, i));
    }
    for (cgltf_size i = 0; i < skin.joints_count; ++i)
    {
        if (!read_spring(skin, i, skeleton, path, error))
        {
            return false;
        }
    }
    skeleton.order = parent_first_order(skeleton.joints);
    read_clips(*data, skin, skeleton);
    read_geometry(*mesh_node->mesh, mesh);
    if (mesh.vertices.empty())
    {
        return fail(error, path + ": skinned mesh has no primitive with POSITION/JOINTS_0/WEIGHTS_0");
    }
    *skinned = true;
    return true;
}

} // namespace gamic
