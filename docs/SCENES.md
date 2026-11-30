# Scenes and prefabs

Scenes (`assets/scenes/*.json`) and prefabs (`assets/prefabs/*.json`) are plain JSON. A game loads
one with `api->load_scene("scenes/testbed.json")`; a scenario or `--scene` can override it.

```json
{
  "game": "testbed",
  "description": "optional",
  "entities": [
    { "name": "sun", "components": { "DirectionalLight": { "direction": [-0.4, -1, -0.3] } } },
    { "name": "crate_0", "prefab": "prefabs/crate.json",
      "components": { "Transform": { "position": [5, 0.5, 2] } } }
  ]
}
```

- `game` (optional) scopes the file for `gamic --validate --game <name>`.
- Each entity: optional `name`, optional `prefab` (merged first), `components` (merged per field,
  so you only list what differs). Entities are created before any component is applied, so
  entity fields may reference names defined later in the file.
- Prefabs have the same shape as one entity (`name`, `components`, optionally their own `prefab`).

## Field value formats

| Type | JSON |
|---|---|
| f32 / i32 / u32 / u64 / bool | number / bool |
| enum (u32 with names) | `"dynamic"` or the number |
| vec2 / vec3 | `[x, y]`, `[x, y, z]`; vec3 also accepts one number (`"scale": 2`) |
| quat | `[x, y, z, w]`, `{"euler": [pitch, yaw, roll]}` (degrees), `{"axis": [0,1,0], "angle": 90}` |
| color | `[r, g, b]`, `[r, g, b, a]`, `"#rrggbb"`, `"#rrggbbaa"` |
| entity | `"name"`, `"name#index"` (dump key), numeric id, or `null` |
| mesh / texture / sound | path under `assets/`, or `"builtin:cube|plane|sphere|capsule"` for meshes |
| string (char[N]) | string shorter than N |
| fixed array (T[N]) | `[a, b, ...]` with up to N elements; missing trailing elements keep their defaults |

Unknown components/fields and bad values fail with a message that lists the valid options.

## Built-in components

| Component | Fields (defaults) |
|---|---|
| Transform | position [0,0,0], rotation identity, scale [1,1,1] |
| MeshRenderer | mesh, texture, color white, emissive 0, cast_shadows true, visible true |
| Sprite | texture, size [1,1], color, uv_min/uv_max (equal ⇒ full), order 0 |
| SpriteAnimator | cell [16,16] (frame px), origin [0,0] (frame 0 top-left px), stride [0,0] (⇒ cell; a strip with 1 px gaps: cell + 1), columns 1, frames [...] (sheet frame indices, up to 16), count 1 (frames used), fps 8, loop true, playing true, time 0. Engine-managed: frame. Sets the Sprite's uv rect every tick; switch clips from code with `sprite_play(anim, {1, 0, 2, 0}, 8)` |
| Camera | fov_y_deg 60, near_plane 0.1, far_plane 500, ortho_height 0 (>0 ⇒ ortho), fog_density 0, active true |
| DirectionalLight | direction, color, intensity 1, ambient, shadow_extent 25 |
| RigidBody | motion static\|dynamic\|kinematic, shape box\|sphere\|capsule, half_extents, radius, half_height, mass (0 ⇒ density), friction 0.5, restitution 0, linear/angular_velocity, is_sensor |
| CharacterController | radius 0.4, half_height 0.5, max_slope_deg 50, gravity_scale 1, velocity, on_ground (output) |
| LimbIK | joint ["", ...] (up to 4 end joints: a hand, a foot), target / hint [[x,y,z], ...] (model space), weight [0..1, ...]: two-bone IK after the clip |
| Animator | clip "" (glTF clip name), time 0, speed 1, loop true, playing true, fade 0 (seconds to crossfade into a newly set clip; 0 cuts), library "" (a skinned glTF whose clips play on this rig, matched by joint name: one clip set for many characters). Engine-managed: fading, fading_time, blend, last (engine advances time; MeshRenderer must be a skinned glTF) |

Physics shapes are not scaled by `Transform.scale` — set `half_extents`/`radius` explicitly.
Game components (e.g. testbed's `Walker` and `Counter`) work exactly the same way.
