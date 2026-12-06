// Lit 2D. Screen quads are drawn into a G-buffer at the virtual resolution (one texel per art pixel): colour,
// normal + occlusion, glow and the layer (plane, lit). One fullscreen pass then lights every texel by the sun,
// a sky/ground ambient and the point lights, adds the glow and the plane's haze, and blends the result into the
// HDR scene, where bloom and the composite (with its palette snap) take it. Light is computed at the centre of
// the art pixel, so a pixel is one colour at any render scale.
// Group 0: view-projection (the screen camera). Group 1: the quad's textures.
@group(0) @binding(0) var<uniform> view_proj: mat4x4f;
@group(1) @binding(0) var colour_tex: texture_2d<f32>;
@group(1) @binding(1) var normal_tex: texture_2d<f32>;
@group(1) @binding(2) var glow_tex: texture_2d<f32>;
@group(1) @binding(3) var smp: sampler;

struct QuadIn {
    @location(0) pos: vec2f,
    @location(1) uv: vec2f,
    @location(2) color: vec4f,
    @location(3) layer: vec4f,  // plane, lit, mirrored x (-1), mirrored y (-1)
    @location(4) motion: vec4f, // depth in the play plane, sway (px), time (s)
};

struct QuadOut {
    @builtin(position) pos: vec4f,
    @location(0) uv: vec2f,
    @location(1) color: vec4f,
    @location(2) layer: vec4f,
    @location(3) motion: vec4f,
};

struct GBuffer {
    @location(0) colour: vec4f,
    @location(1) normal: vec4f,   // x, y (0.5 = 0), occlusion, coverage
    @location(2) glow: vec4f,
    @location(3) params: vec4f,   // plane, lit, depth, coverage
};

@vertex
fn vs_quad(i: QuadIn) -> QuadOut {
    var o: QuadOut;
    o.pos = view_proj * vec4f(i.pos, 0.0, 1.0);
    o.uv = i.uv;
    o.color = i.color;
    o.layer = i.layer;
    o.motion = i.motion;
    return o;
}

// A normal map's alpha: bit 7 set = rigid, clear = sways; bits 0-6 = the px's depth * 126 (127: the layer's).
fn sways(map: vec4f) -> bool {
    return round(map.a * 255.0) < 127.5;
}

fn depth_of(map: vec4f, layer_depth: f32) -> f32 {
    let code = round(map.a * 255.0) % 128.0;
    if (code > 126.5) {
        return layer_depth;
    }
    return code / 126.0;
}

// The wind at a pixel: whole px, held for a sixth of a second, one gust travelling along x for every plant
fn wind(at: vec2f, time: f32, sway: f32) -> f32 {
    let held = floor(time * 6.0) / 6.0;
    let gust = sin(held * 1.3 - at.x * 0.017 + at.y * 0.004) * 0.65 + sin(held * 2.9 - at.x * 0.051) * 0.35;
    return round(gust * sway);
}

@fragment
fn fs_quad(i: QuadOut) -> GBuffer {
    let du = dpdx(i.uv.x); // uv per screen px across
    var uv = i.uv;
    var base = textureSampleLevel(colour_tex, smp, uv, 0.0) * i.color;
    var map = textureSampleLevel(normal_tex, smp, uv, 0.0);
    if (i.motion.y > 0.0) {
        // a swaying px shows what the wind brings it: the leaf upwind; open air upwind leaves it open; a rigid
        // px upwind (the still heart of a crown) leaves it as it is. Rigid px never move
        let rigid = base.a >= 0.004 && !sways(map);
        if (!rigid) {
            let shift = wind(floor(i.pos.xy), i.motion.z, i.motion.y);
            let there_uv = uv - vec2f(shift * du, 0.0);
            let there = textureSampleLevel(colour_tex, smp, there_uv, 0.0) * i.color;
            let there_map = textureSampleLevel(normal_tex, smp, there_uv, 0.0);
            if (there.a >= 0.004 && sways(there_map)) {
                uv = there_uv;
                base = there;
                map = there_map;
            } else if (there.a < 0.004) {
                base = vec4f(0.0); // the leaf here moved off into the open
            }
        }
    }
    let glow = textureSampleLevel(glow_tex, smp, uv, 0.0).rgb;
    if (base.a < 0.004) {
        discard;
    }
    let normal = (map.rg * 2.0 - 1.0) * i.layer.zw;
    var g: GBuffer;
    g.colour = base;
    g.normal = vec4f(normal * 0.5 + 0.5, map.b, base.a);
    g.glow = vec4f(glow * i.color.a, base.a);
    g.params = vec4f(i.layer.x, i.layer.y, depth_of(map, i.motion.x), base.a);
    return g;
}

// An additive quad (a flash, a glow sprite, a beam of light) adds light only: its colour goes to the glow target.
@fragment
fn fs_quad_add(i: QuadOut) -> GBuffer {
    let base = textureSampleLevel(colour_tex, smp, i.uv, 0.0) * i.color;
    var g: GBuffer;
    g.glow = vec4f(base.rgb * base.a, base.a);
    return g;
}

// ---- the light pass

struct Point {
    pos: vec4f,   // x, y (virtual px), height, radius
    color: vec4f, // rgb times intensity
};

struct Light {
    sun_toward: vec4f,
    sun: vec4f,
    sky: vec4f,
    ground: vec4f,
    haze: vec4f,        // rgb, share at plane 1
    params: vec4f,      // point lights, glow gain, G-buffer width, height
    far_ambient: vec4f, // rgb, a: on
    rim: vec4f,         // rgb * intensity, width px
    shading: vec4f,     // shadow, shadow reach, glow spill, spill radius
    dapple: vec4f,      // strength, scale px, world origin x, y
    misc: vec4f,        // time, view, dither
    points: array<Point, 32>,
};

@group(0) @binding(0) var g_colour: texture_2d<f32>;
@group(0) @binding(1) var g_normal: texture_2d<f32>;
@group(0) @binding(2) var g_glow: texture_2d<f32>;
@group(0) @binding(3) var g_params: texture_2d<f32>;
@group(0) @binding(4) var<uniform> light: Light;

struct FullOut {
    @builtin(position) pos: vec4f,
    @location(0) uv: vec2f,
};

@vertex
fn vs_full(@builtin(vertex_index) i: u32) -> FullOut {
    let p = vec2f(f32((i << 1u) & 2u), f32(i & 2u));
    var o: FullOut;
    o.pos = vec4f(p * 2.0 - 1.0, 0.0, 1.0);
    o.uv = vec2f(p.x, 1.0 - p.y);
    return o;
}

// One texel of the G-buffer: coverage, plane, lit, depth (all divided by coverage); coverage 0 off the buffer
fn layer_at(texel: vec2i) -> vec4f {
    let size = vec2i(light.params.zw);
    if (any(texel < vec2i(0)) || any(texel >= size)) {
        return vec4f(0.0);
    }
    let params = textureLoad(g_params, texel, 0);
    let cover = params.a;
    if (cover < 0.004) {
        return vec4f(0.0);
    }
    return vec4f(cover, params.rgb / cover);
}

fn hash(cell: vec2f) -> f32 {
    return fract(sin(dot(cell, vec2f(127.1, 311.7))) * 43758.5453);
}

fn value_noise(at: vec2f) -> f32 {
    let cell = floor(at);
    let part = at - cell;
    let ease = part * part * (3.0 - 2.0 * part);
    let top = mix(hash(cell), hash(cell + vec2f(1.0, 0.0)), ease.x);
    let bottom = mix(hash(cell + vec2f(0.0, 1.0)), hash(cell + vec2f(1.0, 1.0)), ease.x);
    return mix(top, bottom, ease.y);
}

// 4 x 4 ordered dither, 0..1
fn bayer(texel: vec2i) -> f32 {
    let matrix = array<f32, 16>(0.0, 8.0, 2.0, 10.0, 12.0, 4.0, 14.0, 6.0, 3.0, 11.0, 1.0, 9.0, 15.0, 7.0,
                                13.0, 5.0);
    return (matrix[(texel.y & 3) * 4 + (texel.x & 3)] + 0.5) / 16.0;
}

@fragment
fn fs_resolve(i: FullOut) -> @location(0) vec4f {
    let size = light.params.zw;
    let texel = vec2i(clamp(floor(i.uv * size), vec2f(0.0), size - 1.0));
    let colour = textureLoad(g_colour, texel, 0);
    let cover = colour.a;
    if (cover < 0.004) {
        discard;
    }
    // the targets were blended over a cleared texel: divide the coverage back out
    let albedo = colour.rgb / cover;
    let map = textureLoad(g_normal, texel, 0) / cover;
    let glow = textureLoad(g_glow, texel, 0).rgb / cover;
    let params = textureLoad(g_params, texel, 0) / cover;
    let flat_xy = map.rg * 2.0 - 1.0;
    let normal = vec3f(flat_xy, sqrt(max(0.0, 1.0 - dot(flat_xy, flat_xy))));
    let occlusion = map.b;
    let plane = clamp(params.r, 0.0, 1.0);
    let lit = clamp(params.g, 0.0, 1.0);
    let depth = params.b;
    let toward = normalize(light.sun_toward.xyz);
    let sun_dir = normalize(light.sun_toward.xy + vec2f(1e-5, 0.0)); // toward the sun on the screen
    let play = plane < 0.02 && lit > 0.0;

    // shadows: a nearer surface of the play plane, up the sun's path within reach of the depth between
    // them, keeps the sun off (the planes behind are not reached: their light stays on their own layer)
    var sunlit = 1.0;
    if (play && light.shading.x > 0.0) {
        for (var step = 1; step <= 48; step++) {
            let other = layer_at(texel + vec2i(round(sun_dir * f32(step))));
            if (other.x < 0.5 || other.y >= 0.02 || other.z <= 0.0) {
                continue;
            }
            let gap = depth - other.w;
            if (gap > 0.04 && f32(step) <= gap * light.shading.y) {
                sunlit = 1.0 - light.shading.x;
                break;
            }
        }
    }
    // patches of sun through leaves overhead on the play plane, held still for half a second at a time, fixed
    // to the world
    if (light.dapple.x > 0.0 && play) {
        let world = (vec2f(texel) + light.dapple.zw) / max(light.dapple.y, 1.0);
        let drift = floor(light.misc.x * 2.0) / 2.0 * 0.03;
        let leaves = value_noise(world + vec2f(drift, drift * 0.4)) * 0.65 + value_noise(world * 2.3) * 0.35;
        let open = select(0.0, 1.0, leaves > 0.52);
        sunlit *= 1.0 - light.dapple.x * (1.0 - open);
    }

    // the sky above, the ground below; the sun on what faces it
    let up = -normal.y * 0.5 + 0.5;
    var ambient = mix(light.ground.rgb, light.sky.rgb, up) * occlusion;
    if (light.far_ambient.a > 0.0) {
        ambient *= mix(vec3f(1.0), light.far_ambient.rgb, plane);
    }
    let sun = light.sun.rgb * max(dot(normal, toward), 0.0) * sunlit;
    var shade = ambient + sun;
    // the rim: a px whose next px toward the sun is open (or farther back) is an edge the sun grazes
    if (light.rim.w > 0.0 && lit > 0.0) {
        var edge = false;
        for (var step = 1; step <= i32(light.rim.w); step++) {
            let other = layer_at(texel + vec2i(round(sun_dir * f32(step))));
            if (other.x < 0.5 || other.y > plane + 0.03 || (play && other.w > depth + 0.08)) {
                edge = true;
                break;
            }
        }
        if (edge && dot(flat_xy, sun_dir) > -0.2) {
            shade += light.rim.rgb * sunlit * (1.0 - plane * 0.6);
        }
    }
    // point lights, at the art pixel's centre; they reach the far planes less
    let at = vec2f(texel) + 0.5;
    let count = u32(light.params.x);
    var lamps = vec3f(0.0);
    for (var k = 0u; k < count; k++) {
        let point = light.points[k];
        let to = vec3f(point.pos.xy - at, point.pos.z);
        let distance = length(to);
        let fall = clamp(1.0 - distance / max(point.pos.w, 1.0), 0.0, 1.0);
        let facing = max(dot(normal, to / max(distance, 0.001)), 0.0) * 0.7 + 0.3;
        lamps += point.color.rgb * (fall * fall * facing * (1.0 - plane));
    }
    // glow lights its neighbourhood: what emits is a light
    var spill = vec3f(0.0);
    if (light.shading.z > 0.0) {
        let radius = max(light.shading.w, 1.0);
        for (var ring = 1; ring <= 2; ring++) {
            for (var k = 0; k < 8; k++) {
                let angle = f32(k) * 0.7853982 + f32(ring) * 0.39;
                let offset = vec2i(round(vec2f(cos(angle), sin(angle)) * radius * f32(ring) * 0.5));
                let tap = texel + offset;
                if (all(tap >= vec2i(0)) && all(tap < vec2i(size))) {
                    spill += textureLoad(g_glow, tap, 0).rgb;
                }
            }
        }
        spill *= light.shading.z / 16.0 * (1.0 - plane);
    }
    shade += lamps + spill;

    var c = albedo * mix(vec3f(1.0), shade, lit) + glow * light.params.y;
    c = mix(c, light.haze.rgb, plane * light.haze.a);
    if (light.misc.z > 0.0 && lit > 0.0) {
        c += (bayer(texel) - 0.5) * light.misc.z;
    }

    // the debug views: one input of the light at a time, unsnapped
    let view = i32(light.misc.y);
    if (view == 1) {
        c = albedo;
    } else if (view == 2) {
        c = vec3f(map.rg, 0.5);
    } else if (view == 3) {
        c = vec3f(0.5) * mix(vec3f(1.0), shade, lit);
    } else if (view == 4) {
        c = vec3f(occlusion);
    } else if (view == 5) {
        c = vec3f(sunlit * max(dot(normal, toward), 0.0));
    } else if (view == 6) {
        c = glow * light.params.y + spill;
    } else if (view == 7) {
        c = vec3f(select(0.0, depth, plane < 0.02), 0.0, plane);
    }
    return vec4f(c * cover, cover);
}
