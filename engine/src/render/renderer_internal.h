// Shared between renderer.cpp and renderer_device.cpp: formats, limits, uniform layouts.
// Uniform structs must match the WGSL structs in engine/shaders/common.wgsl.
#pragma once

#include "assets/skeleton.h"

#include <gamic/math.h>

#include <webgpu/webgpu_cpp.h>

#include <cstdint>
#include <string>

namespace gamic {

constexpr uint32_t kMaxQuads = 65536;
constexpr uint32_t kShadowSize = 2048;
constexpr wgpu::TextureFormat kColorFormat = wgpu::TextureFormat::RGBA8Unorm;
constexpr wgpu::TextureFormat kDepthFormat = wgpu::TextureFormat::Depth32Float;
constexpr uint64_t kUniformStride = 256; // minUniformBufferOffsetAlignment
constexpr uint64_t kJointBlock = sizeof(Mat4) * kMaxJoints;

struct FrameUniforms {
    Mat4 view_proj;
    Mat4 light_view_proj;
    float light_dir[4], light_color[4], ambient[4], camera_pos[4], fog[4], params[4];
};
struct ObjectUniforms {
    Mat4 model;
    Mat4 normal_matrix;
    float color[4];
    float extra[4];
};
static_assert(sizeof(FrameUniforms) <= kUniformStride && sizeof(ObjectUniforms) <= kUniformStride);

std::string to_string(wgpu::StringView s);

} // namespace gamic
