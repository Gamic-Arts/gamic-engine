// Prelude the engine puts in front of every game MESH material shader (see docs/MATERIALS.md).
// A material file defines:
//   @vertex   fn vs_main(v: VertexIn) -> <your struct with @builtin(position)>
//   @fragment fn fs_main(<your struct>) -> @location(0) vec4f   (HDR: values > 1 glow with bloom)
#include "common.wgsl"

@group(2) @binding(0) var albedo: texture_2d<f32>;   // MeshRenderer.texture (white if none)
@group(2) @binding(1) var albedo_smp: sampler;
@group(2) @binding(2) var shadow_map: texture_depth_2d;   // the sun's shadows: shadow_at(world, normal) below
@group(2) @binding(3) var shadow_smp: sampler;            // unused: compares are done by hand (shadows.wgsl)
#include "shadows.wgsl"

struct VertexIn {
    @location(0) position: vec3f,
    @location(1) normal: vec3f,
    @location(2) uv: vec2f,
    @location(5) color: vec4f, // vertex color (glTF COLOR_0; white when the mesh has none)
    @builtin(instance_index) instance: u32,
};

fn camera_position() -> vec3f { return frame.camera_pos.xyz; }
fn time() -> f32 { return frame.camera_pos.w; }
fn world_position(v: VertexIn) -> vec4f { return instances[v.instance].model * vec4f(v.position, 1.0); }
fn world_normal(v: VertexIn) -> vec3f { return normalize((instances[v.instance].normal_matrix * vec4f(v.normal, 0.0)).xyz); }
fn clip_position(world: vec4f) -> vec4f { return frame.view_proj * world; }
// Engine fog (Camera.fog_density toward the clear color).
fn apply_fog(c: vec3f, world: vec3f) -> vec3f {
    let d = length(frame.camera_pos.xyz - world) * frame.fog.a;
    return mix(c, frame.fog.rgb, saturate(1.0 - exp(-d * d)));
}
