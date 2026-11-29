// Shadow-map sampling for lit mesh shaders: included by mesh.wgsl and by the material preludes, which
// declare shadow_map (group 2, binding 2). shadow_at(world, normal) is the helper materials use.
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

// 1 = lit by the sun, 0 = in shadow (1 when shadows are off), for a world-space point and its normal.
fn shadow_at(world: vec3f, n: vec3f) -> f32 {
    if (frame.params.x < 0.5) {
        return 1.0;
    }
    let ndl = max(dot(normalize(n), normalize(-frame.light_dir.xyz)), 0.0);
    return shadow_factor(frame.light_view_proj * vec4f(world, 1.0), frame.params.y, ndl);
}
