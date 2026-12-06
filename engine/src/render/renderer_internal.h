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
constexpr wgpu::TextureFormat kSceneFormat = wgpu::TextureFormat::RGBA16Float; // HDR scene
constexpr wgpu::TextureFormat kOutputFormat = wgpu::TextureFormat::RGBA8Unorm; // display image
constexpr wgpu::TextureFormat kDepthFormat = wgpu::TextureFormat::Depth32Float;
constexpr uint64_t kUniformStride = 256; // minUniformBufferOffsetAlignment
constexpr uint64_t kJointBlock = sizeof(Mat4) * kMaxJoints;

struct FrameUniforms
{
    Mat4 view_proj;
    Mat4 light_view_proj;
    float light_dir[4];
    float light_color[4];
    float ambient[4];
    float camera_pos[4];
    float fog[4];
    float params[4];
};
struct InstanceData
{
    Mat4 model;
    Mat4 normal_matrix;
    float color[4];
    float extra[4]; // x: emissive
    float params[8];
    uint32_t
        morph[4]; // skinned meshes: first vec4 of the mesh's deltas in morphs[], vertex count, target count
    float weights[8]; // MeshRenderer.morph
};
struct PostUniforms
{
    float texel[2];
    float threshold;
    float knee;
    float strength;
    float radius;
    float srgb;
    float snap; // 1: snap to the palette (lut binding)
};
// Lit 2D's light (lit2d.wgsl `Light`).
struct Lit2DUniforms
{
    float sun_toward[4];
    float sun[4];
    float sky[4];
    float ground[4];
    float haze[4];
    float params[4];      // x: point lights, y: emissive gain, z, w: G-buffer size
    float far_ambient[4]; // rgb, a: on
    float rim[4];         // rgb * intensity, width
    float shading[4];     // shadow, shadow reach, glow spill, spill radius
    float dapple[4];      // strength, scale, world origin x, y
    float misc[4];        // time, debug view, dither
    float points[32][8];  // position x, y, height, radius; colour rgb * intensity, unused
};
constexpr uint32_t kLutSide = 32; // the palette lookup table's steps per channel
struct PostMaterialUniforms
{
    float texel[2];
    float pad[2];
    float params[16];
};
static_assert(sizeof(FrameUniforms) <= kUniformStride);
static_assert(sizeof(InstanceData) == 240);
static_assert(sizeof(PostUniforms) == 32);

// A WebGPU string (a message or a name) as a std::string.
std::string to_string(wgpu::StringView text);

} // namespace gamic
