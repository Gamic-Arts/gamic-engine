// Lit meshes: directional light + hemispheric ambient + 3x3 PCF shadow map + exp^2 distance fog.
// vs_main: static meshes (instanced). vs_skinned: GPU-skinned meshes (up to 128 joints, 4 weights).
#include "common.wgsl"

@group(2) @binding(0) var albedo: texture_2d<f32>;
@group(2) @binding(1) var albedo_smp: sampler;
@group(2) @binding(2) var shadow_map: texture_depth_2d;
@group(2) @binding(3) var shadow_smp: sampler; // unused: depth compares are done by hand (below)

struct VSOut {
    @builtin(position) pos: vec4f,
    @location(0) world_pos: vec3f,
    @location(1) normal: vec3f,
    @location(2) uv: vec2f,
    @location(3) light_pos: vec4f,
    @location(4) @interpolate(flat) instance: u32,
    @location(5) color: vec4f, // vertex color (glTF COLOR_0; white for meshes without one)
};

fn finish(p: vec4f, n: vec4f, uv: vec2f, ii: u32, color: vec4f) -> VSOut {
    let inst = instances[ii];
    var o: VSOut;
    let world = inst.model * p;
    o.world_pos = world.xyz;
    o.pos = frame.view_proj * world;
    o.normal = normalize((inst.normal_matrix * n).xyz);
    o.uv = uv;
    o.light_pos = frame.light_view_proj * world;
    o.instance = ii;
    o.color = color;
    return o;
}

@vertex
fn vs_main(@location(0) pos: vec3f, @location(1) normal: vec3f, @location(2) uv: vec2f,
           @location(5) color: vec4f, @builtin(instance_index) ii: u32) -> VSOut {
    return finish(vec4f(pos, 1.0), vec4f(normal, 0.0), uv, ii, color);
}

@vertex
fn vs_skinned(@location(0) pos: vec3f, @location(1) normal: vec3f, @location(2) uv: vec2f,
              @location(3) joint_ids: vec4u, @location(4) weights: vec4f, @location(5) color: vec4f,
              @builtin(instance_index) ii: u32, @builtin(vertex_index) vi: u32) -> VSOut {
    let skin = skin_matrix(joint_ids, weights);
    return finish(skin * vec4f(pos + morph_offset(ii, vi), 1.0), skin * vec4f(normal, 0.0), uv, ii, color);
}

// Depth-compare of the 4 texels around uv, blended bilinearly: what a LessEqual comparison sampler
// returns, done by hand because some Metal drivers (the iOS simulator) have no compare samplers.
fn shadow_tap(uv: vec2f, depth: f32) -> f32 {
    let size = vec2f(textureDimensions(shadow_map));
    let st = uv * size - 0.5;
    let i = vec2i(floor(st));
    let f = fract(st);
    let m = vec2i(size) - 1;
    let s00 = select(0.0, 1.0, depth <= textureLoad(shadow_map, clamp(i, vec2i(0), m), 0));
    let s10 = select(0.0, 1.0, depth <= textureLoad(shadow_map, clamp(i + vec2i(1, 0), vec2i(0), m), 0));
    let s01 = select(0.0, 1.0, depth <= textureLoad(shadow_map, clamp(i + vec2i(0, 1), vec2i(0), m), 0));
    let s11 = select(0.0, 1.0, depth <= textureLoad(shadow_map, clamp(i + vec2i(1, 1), vec2i(0), m), 0));
    return mix(mix(s00, s10, f.x), mix(s01, s11, f.x), f.y);
}

fn shadow_factor(light_pos: vec4f, texel: f32, ndl: f32) -> f32 {
    let p = light_pos.xyz / light_pos.w;
    let uv = vec2f(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5);
    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0 || p.z > 1.0) {
        return 1.0;
    }
    let bias = max(0.0025 * (1.0 - ndl), 0.0006);
    var sum = 0.0;
    for (var y = -1; y <= 1; y++) {
        for (var x = -1; x <= 1; x++) {
            sum += shadow_tap(uv + vec2f(f32(x), f32(y)) * texel, p.z - bias);
        }
    }
    return sum / 9.0;
}

@fragment
fn fs_main(i: VSOut) -> @location(0) vec4f {
    let inst = instances[i.instance];
    let tex = textureSample(albedo, albedo_smp, i.uv);
    if (tex.a < 0.5) {
        discard; // alpha-tested texels (hair strands, lashes, cut-outs); untextured meshes sample white
    }
    let base = tex * inst.color * i.color;
    let n = normalize(i.normal);
    let l = normalize(-frame.light_dir.xyz);
    let ndl = max(dot(n, l), 0.0);
    var lit = 1.0;
    if (frame.params.x > 0.5) {
        lit = shadow_factor(i.light_pos, frame.params.y, ndl);
    }

    let v = normalize(frame.camera_pos.xyz - i.world_pos);
    let h = normalize(l + v);
    let spec = pow(max(dot(n, h), 0.0), 32.0) * 0.15 * ndl;

    let amb = frame.ambient.rgb * (0.65 + 0.35 * n.y);
    var c = base.rgb * (amb + frame.light_color.rgb * ndl * lit) + frame.light_color.rgb * spec * lit;
    c = mix(c, base.rgb, saturate(inst.extra.x));

    let dist = length(frame.camera_pos.xyz - i.world_pos);
    let fog = 1.0 - exp(-frame.fog.a * dist * frame.fog.a * dist);
    c = mix(c, frame.fog.rgb, saturate(fog));
    return vec4f(c, base.a);
}
