// Depth-only shadow pass (no fragment stage). vs_main: static meshes, vs_skinned: skinned.
#include "common.wgsl"

@vertex
fn vs_main(@location(0) pos: vec3f, @builtin(instance_index) ii: u32) -> @builtin(position) vec4f {
    return frame.light_view_proj * instances[ii].model * vec4f(pos, 1.0);
}

@vertex
fn vs_skinned(@location(0) pos: vec3f, @location(3) joint_ids: vec4u, @location(4) weights: vec4f,
              @builtin(instance_index) ii: u32, @builtin(vertex_index) vi: u32) -> @builtin(position) vec4f {
    return frame.light_view_proj * instances[ii].model * skin_matrix(joint_ids, weights) * vec4f(pos + morph_offset(ii, vi), 1.0);
}
