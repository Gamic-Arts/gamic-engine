// Shared between the renderer's .cpp files: formats, limits, uniform layouts.
// Uniform/storage structs must match the WGSL structs in engine/shaders/common.wgsl and post.wgsl.
#pragma once

#include "assets/skeleton.h"

#include <gamic/math.h>

#include <webgpu/webgpu_cpp.h>

#include <cstdint>
#include <string>

namespace gamic {

constexpr uint32_t kMaxQuads = 65536;
constexpr uint32_t kShadowSize = 2048;
constexpr wgpu::TextureFormat kSceneFormat = wgpu::TextureFormat::RGBA16Float;  // HDR scene
constexpr wgpu::TextureFormat kOutputFormat = wgpu::TextureFormat::RGBA8Unorm;  // display image
constexpr wgpu::TextureFormat kDepthFormat = wgpu::TextureFormat::Depth32Float;
constexpr uint64_t kUniformStride = 256; // minUniformBufferOffsetAlignment
constexpr uint64_t kJointBlock = sizeof(Mat4) * kMaxJoints;

struct FrameUniforms {
    Mat4 view_proj;
    Mat4 light_view_proj;
    float light_dir[4], light_color[4], ambient[4], camera_pos[4], fog[4], params[4];
};
struct InstanceData {
    Mat4 model;
    Mat4 normal_matrix;
    float color[4];
    float extra[4]; // x: emissive
    float params[8];
    uint32_t morph[4];  // skinned meshes: first vec4 of the mesh's deltas in morphs[], vertex count, target count
    float weights[8];   // MeshRenderer.morph
};
struct PostUniforms {
    float texel[2];
    float threshold, knee, strength, radius, srgb, pad;
};
struct PostMaterialUniforms {
    float texel[2];
    float pad[2];
    float params[16];
};
static_assert(sizeof(FrameUniforms) <= kUniformStride);
static_assert(sizeof(InstanceData) == 240);
static_assert(sizeof(PostUniforms) == 32);

std::string to_string(wgpu::StringView s);

} // namespace gamic
