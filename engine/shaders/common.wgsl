// Shared by mesh.wgsl and shadow.wgsl (pulled in with `#include "common.wgsl"`, which the engine
// expands when it loads a shader). Layout must match FrameUniforms / ObjectUniforms in renderer.

struct Frame {
    view_proj: mat4x4f,
    light_view_proj: mat4x4f,
    light_dir: vec4f,   // xyz: direction the light travels
    light_color: vec4f, // rgb * intensity
    ambient: vec4f,
    camera_pos: vec4f,
    fog: vec4f,         // rgb: fog color, a: density
    params: vec4f,      // x: shadows enabled, y: shadow texel size
};

struct Object {
    model: mat4x4f,
    normal_matrix: mat4x4f,
    color: vec4f,
    extra: vec4f, // x: emissive
};

@group(0) @binding(0) var<uniform> frame: Frame;
@group(1) @binding(0) var<uniform> object: Object;
@group(1) @binding(1) var<uniform> joints: array<mat4x4f, 64>;

fn skin_matrix(ids: vec4u, weights: vec4f) -> mat4x4f {
    return joints[ids.x] * weights.x + joints[ids.y] * weights.y + joints[ids.z] * weights.z +
           joints[ids.w] * weights.w;
}
