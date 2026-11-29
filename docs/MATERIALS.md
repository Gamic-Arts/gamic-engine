# Materials, post-processing and effects

## Materials

The built-in lit shader alpha-tests its texture: texels with alpha below 0.5 are discarded (hair,
lashes, foliage cut-outs). Untextured meshes sample white, so they are unaffected.

A material is a JSON file under `assets/materials/` pointing at a WGSL shader plus render state:

```json
{ "shader": "shaders/glow.wgsl", "blend": "additive", "depth_write": false, "cull": "none" }
```

| Key | Values | Default |
|---|---|---|
| `shader` | path to a `.wgsl` file under `assets/` | required |
| `blend` | `opaque` \| `alpha` \| `additive` | `opaque` |
| `depth_test` | bool | `true` |
| `depth_write` | bool | `true` for opaque, else `false` |
| `cull` | `none` \| `back` \| `front` | `none` |
| `post` | `true` for a post-processing shader (see below) | `false` |

Use it from a scene (`"MeshRenderer": {"mesh": "builtin:cube", "material": "materials/glow.json"}`)
or code (`mr->material = g.material("materials/glow.json")`). Shaders hot-reload in a running
windowed engine; a compile error is logged with the file and line (counted in your file) and the
previous version stays. Draws with a broken material fall back to the built-in lit shader.

### Writing a mesh material

The engine puts `engine/shaders/material.wgsl` in front of your file, so you can use:

| Name | What |
|---|---|
| `VertexIn` | `position`, `normal`, `uv`, `color` (vertex color, white if none), `instance` (the vertex shader's argument) |
| `instances[v.instance]` | `model`, `normal_matrix`, `color` (MeshRenderer.color), `extra.x` (emissive), `params[0..2]` (MeshRenderer.params as two vec4) |
| `globals[0..16]` | vec4s the game sets each frame (`v.globals({...})` in render) |
| `frame` | `view_proj`, `camera_pos` (`.w` = time), `fog`, light (see `common.wgsl`) |
| helpers | `world_position(v)`, `world_normal(v)`, `clip_position(world)`, `camera_position()`, `time()`, `apply_fog(color, world)` |
| `albedo`, `albedo_smp` | MeshRenderer.texture (white if none) |
| `shadow_at(world, normal)` | the sun's shadow at a world point: 1 lit, 0 shadowed (1 when shadows are off) |

Materials run on skinned meshes too (Animator): the engine compiles the same file over a second
prelude (`engine/shaders/material_skinned.wgsl`) whose `VertexIn` also has `joints`/`weights` and whose
`world_position` / `world_normal` apply the skin, so a shader written against the helpers works on both.
Skinned meshes carry glTF `COLOR_0` like static ones (`testbed_skinned_material`). Their glTF morph targets (POSITION deltas,
up to 8, in the file's order) are weighted by `MeshRenderer.morph[0..8)` and applied in `world_position`
(and the shadow pass), so a material needs nothing extra (`testbed_morph`).

Define `@vertex fn vs_main(v: VertexIn) -> YourOut` (YourOut has `@builtin(position)`) and
`@fragment fn fs_main(i: YourOut) -> @location(0) vec4f`. The scene is HDR: values above 1 glow
when bloom is on. Example (`assets/shaders/glow.wgsl`):

```wgsl
struct Out { @builtin(position) pos: vec4f, @location(0) color: vec3f, @location(1) normal: vec3f, @location(2) world: vec3f };

@vertex fn vs_main(v: VertexIn) -> Out {
    let inst = instances[v.instance];
    let w = world_position(v);
    var o: Out;
    o.pos = clip_position(w);
    o.color = inst.color.rgb * inst.params[0].x;            // brightness from MeshRenderer.params[0]
    o.normal = world_normal(v);
    o.world = w.xyz;
    return o;
}
@fragment fn fs_main(i: Out) -> @location(0) vec4f {
    let fres = pow(1.0 - abs(dot(normalize(i.normal), normalize(camera_position() - i.world))), 2.0);
    return vec4f(i.color * (0.35 + 1.8 * fres), 1.0);
}
```

### Draw order and batching

`MeshRenderer.order` sorts draws (low first: a sky at `-10`, transparent things high). Draws with the
same order, material, mesh and texture become one instanced draw call, so hundreds of copies of a
mesh cost one call; give them different `color`/`params` to vary them per instance. Scenario
summaries report `render.mesh_batches` and `render.draw_calls`.

## Meshes from code

`g.create_mesh("arch", gamic::meshes::torus(7, 0.3f, 48, 10, kPi))` registers `gen:arch`, usable
from scenes and code. `gamic/meshes.h` has `cylinder`, `cone`, `torus` (arcs too), `sphere`, `box`,
`octahedron`, `tetrahedron`, `icosahedron`, and `append` to merge them with a transform.

## Post-processing

Put a `PostProcess` component on the camera (the first one found is used):

| Field | |
|---|---|
| `bloom_strength` | 0 = off; ~0.5–1 for neon |
| `bloom_threshold` | HDR luminance where bloom starts (1 = only over-bright pixels); strength and threshold behave like three.js `UnrealBloomPass` |
| `bloom_radius` | upsample filter radius in texels |
| `output_srgb` | encode linear colors to sRGB (use when your colors are linear, like three.js) |
| `material` | optional post shader (a material with `"post": true`) |
| `params[16]` | the post shader's `param(0..4)` vec4s |

Order: scene (HDR) → bloom → composite (+sRGB) → your post shader → UI. A post shader defines
`fn post(uv: vec2f) -> vec4f` using `input(uv)` (the composited image), `param(i)`, `texel()` and
`globals[i]` (`engine/shaders/post_material.wgsl`). Game shaders may `#include "file.wgsl"` (relative to
the shader) to share helpers; error line numbers then count the included lines too.

```wgsl
fn post(uv: vec2f) -> vec4f {
    let c = uv - 0.5;
    let off = c * param(0).x;                                  // chromatic aberration
    let rgb = vec3f(input(uv + off).r, input(uv).g, input(uv - off).b);
    return vec4f(rgb * (1.0 - dot(c, c) * param(0).y), 1.0);   // vignette
}
```

## Particles and trails

`ParticleEmitter` (texture, HDR `color`, `rate`, `burst`, `lifetime`, `speed`, `velocity`, `drag`,
`gravity`, `size`, `additive`, `max_particles`, `seed`; output `alive`) and `Trail` (`width`,
`lifetime`, HDR `color`, `texture`, `additive`, `min_distance`, `clear`; output `points`) are
simulated by the engine every tick, deterministically. `g.particle_burst(emitter, origin, n, color)`
emits from any point with the emitter's settings. `textures/glow.png` is a soft radial sprite.

## Screen-space effects and text

In `render`: `v.quad(corners, color, additive)` draws a screen quad (additive = glow);
`v.text(v.font("fonts/x.ttf"), pos, "text", px, color)` draws TrueType text (FreeType; convert WOFF
fonts with `tools/woff_to_ttf.py`). Set `ui::Style::font` to use a font in the UI layer.
