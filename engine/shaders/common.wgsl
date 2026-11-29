// Shared by mesh.wgsl, shadow.wgsl and game materials (pulled in with `#include "common.wgsl"`, which
// the engine expands when it loads a shader). Layouts must match FrameUniforms / InstanceData in
// engine/src/render/renderer_internal.h.

struct Frame {
    view_proj: mat4x4f,
    light_view_proj: mat4x4f,
    light_dir: vec4f,   // xyz: direction the light travels
    light_color: vec4f, // rgb * intensity
    ambient: vec4f,
    camera_pos: vec4f,  // xyz: camera position, w: time (s) the frame shows
    fog: vec4f,         // rgb: fog color, a: density
    params: vec4f,      // x: shadows enabled, y: shadow texel size
};

// Per-instance data. Identical meshes with the same material and texture are drawn as one instanced
// call; read your instance as `instances[i]` where i is the vertex shader's @builtin(instance_index).
struct Instance {
    model: mat4x4f,
    normal_matrix: mat4x4f,
    color: vec4f,
    extra: vec4f,                 // x: emissive
    params: array<vec4f, 2>,      // MeshRenderer.params[0..8): free for materials
    morph: vec4u,                 // skinned meshes: first delta in morphs, vertex count, target count
    weights: array<vec4f, 2>,     // MeshRenderer.morph[0..8)
};

@group(0) @binding(0) var<uniform> frame: Frame;
// Game-defined shader globals (set_shader_globals): 16 vec4s, e.g. time, beat, palette colors.
@group(0) @binding(1) var<uniform> globals: array<vec4f, 16>;
@group(1) @binding(0) var<storage, read> instances: array<Instance>;
@group(1) @binding(1) var<uniform> joints: array<mat4x4f, 128>;
@group(1) @binding(2) var<storage, read> morphs: array<vec4f>;

// A skinned vertex's morph target offset (glTF POSITION deltas weighted by MeshRenderer.morph).
fn morph_offset(ii: u32, vi: u32) -> vec3f {
    let m = instances[ii].morph;
    var d = vec3f(0.0);
    for (var k = 0u; k < m.z; k++) {
        let w = instances[ii].weights[k / 4u][k % 4u];
        if (w != 0.0) { d += morphs[m.x + k * m.y + vi].xyz * w; }
    }
    return d;
}

fn skin_matrix(ids: vec4u, weights: vec4f) -> mat4x4f {
    return joints[ids.x] * weights.x + joints[ids.y] * weights.y + joints[ids.z] * weights.z +
           joints[ids.w] * weights.w;
}
