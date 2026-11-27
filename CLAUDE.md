# vibe — LLM-friendly C++ game engine + games

C++20 engine (SDL3 GPU, HLSL shaders via SDL_shadercross, Jolt Physics, miniaudio, Dear ImGui) with
hot-reloadable game dylibs, a reflected ECS, JSON scenes, skeletal animation, an in-game UI layer,
and agent tooling (headless scenarios, debug server, MCP bridge, asset pipeline).
Two games: **arena** (3D, default) and **orbs** (2D).

## Commands (run from repo root)

```bash
cmake --preset dev                      # configure (first time / after CMakeLists changes)
cmake --build --preset dev              # build engine + both games + tests
ctest --preset dev                      # unit + every scenario + validation + determinism
./build/dev/bin/vibe                    # play arena (windowed, hot reload, debug server :7777)
./build/dev/bin/vibe --game orbs
./build/dev/bin/vibe --scenario assets/scenarios/arena_walk.json   # headless; JSON summary on stdout
./build/dev/bin/vibe --validate --game arena                       # check all scenes/prefabs/scenarios
./build/dev/bin/vibe --serve                                       # headless, paused, remote-controlled
cmake --build --preset dev --target game_arena                     # rebuild only the game (hot reload)
cmake --build --preset dev --target shaders                        # recompile HLSL (running engine hot-reloads)
python3 tools/asset_pipeline.py manifest                           # after adding/changing assets
tools/build_shadercross.sh                                         # one-time: HLSL toolchain (DXC + SPIRV-Cross)
```

Presets: `dev`, `release`, `asan` (ASan+UBSan; crash guard disabled), `xcode` (build/xcode/vibe.xcodeproj,
binaries in build/xcode/bin/Debug; agents should keep using `dev`).

## The verification loop — do this after every change

1. Build: `cmake --build --preset dev`. Fix all warnings in our code.
2. Run the relevant scenario headless. Last stdout line is a JSON summary (`result`, `failures`,
   `screenshots`). Exit codes: 0 pass, 1 expectation failed, 2 setup error, 3 game crashed.
3. For visual changes, **open the screenshot PNGs** under `out/` and look at them.
4. For behavior changes, add/extend a scenario in `assets/scenarios/` with `expect` assertions
   (use `"frame": N` to assert mid-run). Every scenario file is automatically a ctest.
5. Changed a scene/prefab? `vibe --validate --game <name>` reports bad component/field names.
   Added/changed an asset? `python3 tools/asset_pipeline.py manifest` (ctest `assets.pipeline` checks it).
   Changed HLSL? also `cmake --build --preset dev --target update_compiled_shaders` (committed fallbacks).
   UI/inspector changes: `{"cmd":"screenshot","window":true}` captures what the window shows.
6. `ctest --preset dev` before declaring done.

Live inspection (windowed or `--serve`): `tools/vibectl.py status|get player|set ...|step 60|screenshot`.
With the MCP server (`.mcp.json`) you get `vibe_run_scenario`, `vibe_serve`, `vibe_command`,
`vibe_screenshot` tools that return screenshots as images. See docs/DEBUG_SERVER.md.

## Layout

```
engine/include/engine/game_api.h   C ABI between engine and games (the ONLY contract)
engine/include/engine/game.h       C++ helpers: VIBE_REFLECT, vibe::Ecs, Rng, debug draw, aliases
engine/include/engine/math.h       Vec2/Vec3/Quat/Mat4 (RH, +Y up, -Z forward, depth 0..1)
engine/include/engine/ui.h         immediate-mode in-game UI (panels, labels, progress bars, buttons)
engine/shaders/*.hlsl              HLSL shaders -> build/<preset>/shaders/*.msl|.spv via shadercross
engine/shaders/compiled/           committed shader outputs (used when shadercross isn't installed)
engine/src/app/        main loop + modes (app.cpp), API table (app_api), render systems (app_render),
                       debug commands / validate / record (app_debug)
engine/src/world/      ECS (world), reflection + migration (types), JSON (serialize)
engine/src/render/     SDL GPU renderer: shadow pass, meshes, sprites, lines, UI text, screenshots
engine/src/assets/     path <-> handle registry, builtin meshes, glTF (cgltf), skinning + clips (skeleton)
engine/src/physics/    Jolt bodies + CharacterVirtual synced with ECS components
engine/src/audio/      miniaudio playback (disabled headless)
engine/src/debug/      TCP debug server, ImGui inspector
engine/src/host/       game dylib loading, hot reload, crash guard
engine/src/{core,input,scenario}/  logging/args/timestep, action input, scenario format
games/arena/src/arena.cpp          3D game     games/orbs/src/orbs.cpp   2D game
assets/                config/ scenes/ prefabs/ scenarios/ textures/ models/ sounds/ (all text/PNG/WAV/glTF)
tools/                 vibectl.py, vibe_mcp.py, asset_pipeline.py, gen_placeholder_art.py, build_shadercross.sh
docs/                  ARCHITECTURE, SCENES, SCENARIOS, DEBUG_SERVER
```

## Writing game code

- Game state = one reflected struct (`VIBE_REFLECT`); everything else lives in ECS components.
- Components are plain structs with default member initializers + `VIBE_REFLECT(T, VIBE_F(T, field), ...)`
  in the same namespace, listed in the exports' `components` array. They are then usable from
  scene JSON, visible in dumps, editable in the inspector/debug server.
- Field macros: `VIBE_F` (f32/i32/u32/u64/bool/Vec2/Vec3/Quat/VibeColor/VibeMesh/VibeTexture/VibeSound,
  char[N], fixed arrays), `VIBE_F_ENUM(T, f, "a|b|c")`, `VIBE_F_ENTITY`, `VIBE_F_BYTES` (opaque, e.g. Rng).
- Access: `vibe::Ecs ecs{api}; ecs.get<Transform>(e)`, `ecs.each<Transform, Player>([&](VibeEntity e, Transform& t, Player& p){...})`.
  Component pointers are invalidated by add/remove of that type or destroy — re-fetch after.
- Built-ins the engine simulates/renders: Transform, MeshRenderer, Sprite, Camera, DirectionalLight,
  RigidBody (Jolt), CharacterController (Jolt CharacterVirtual), Animator (skinned glTF clips). Edit Transform/velocity to
  teleport/push; read `api->contacts()` for collision/sensor events; `api->raycast(...)`.
- Prefer data in scenes/prefabs (tuning values in components) over constants in code.
- In-game UI: write ONE layout function taking `const ui::Ui&`; call it from `update` with
  `Ui::Mode::Input` (buttons return clicks) and from `render` with `Ui::Mode::Draw`. Pointer input is
  per-tick and scriptable (`{"frame": N, "pointer": [x, y], "down": true}`), so UI is testable.

## Hot reload rules

The engine owns game state and the world and keeps them across reloads.
- **Layouts migrate automatically** (matching field name + type are kept; new fields get defaults;
  the log lists every change). No version numbers to bump.
- State/components must be trivially copyable: no `std::string`/`std::vector`/pointers/virtuals.
  Use fixed arrays, `VibeEntity`, and asset handles. No pointers into the dylib (string literals!).
- No mutable globals/statics in game code — they reset on reload.
- `update` must be deterministic: only `frame->dt`/`frame->time`, input via the API, `vibe::Rng`
  stored in state. Never wall-clock time or `rand()`.
- `render` must not mutate simulation state. Components render automatically; `render` is for HUD
  (`draw_text`, `draw_rect`) and `debug_line`.
- Changing `game_api.h` → bump `VIBE_ENGINE_API_VERSION` and rebuild everything.

## Conventions

- C++20, `.clang-format`, engine code in `namespace vibe`, files < ~500 lines, one module per folder.
- Errors must be actionable: say what failed, where, and list valid alternatives.
- Engine logging: `VIBE_INFO/WARN/ERROR("category", fmt, ...)`. Game: `vibe::logf(api, level, ...)`.
- Input is action-based (`assets/config/input.json`); never read raw keys in game code.
- Third-party deps are pinned in `cmake/Dependencies.cmake` only.

## Don't

- Don't add engine features the games don't need.
- Don't link engine code into a game target — go through `VibeEngineAPI`.
- Don't commit `build/` or `out/`.
