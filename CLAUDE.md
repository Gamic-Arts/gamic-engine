# Gamic Engine — LLM-friendly C++ game engine

C++20 engine (SDL3 platform layer, WebGPU via Dawn with WGSL shaders, miniaudio, Dear ImGui) with
hot-reloadable game dylibs, a reflected ECS, JSON scenes, skeletal animation, an in-game UI layer,
and agent tooling (headless scenarios, debug server, MCP bridge, asset pipeline).
Games live in their own repos and include this one as a git submodule (`gamic/`; see README
"Making a game"). Here: sample games **testbed** (3D, default; exercises engine features for tests)
and **orbs** (2D). Engine changes must keep both working: `ctest --preset dev`.

## Commands (run from repo root)

```bash
cmake --preset dev                      # configure (first time / after CMakeLists changes)
cmake --build --preset dev              # build engine + sample games + tests
ctest --preset dev                      # unit + every scenario + validation + determinism + lint
python3 tools/lint.py --fix                                        # format, then check names/size (docs/CONVENTIONS.md)
./build/dev/bin/gamic                   # play testbed (windowed, hot reload, debug server :7777)
./build/dev/bin/gamic --game orbs
./build/dev/bin/gamic --scenario assets/scenarios/testbed_character.json   # headless; JSON summary on stdout
./build/dev/bin/gamic --validate --game testbed                     # check all scenes/prefabs/scenarios
./build/dev/bin/gamic --serve                                       # headless, paused, remote-controlled
cmake --build --preset dev --target game_testbed                   # rebuild only the game (hot reload)
python3 tools/asset_pipeline.py manifest                           # after adding/changing assets
cmake --preset ios-sim && cmake --build --preset ios-sim           # shipping app (also ship-mac, ios, web)
cmake --preset android && cmake --build --preset android         # Android APK (ANDROID_NDK_HOME; adb install build/android/bin/<game>.apk)
# web preset: set(GAMIC_WEB_SHELL page.html) before gamic_add_game for the game's own loading page (cmake/web_shell.html is the base);
#   the safe area follows the browser's env(safe-area-inset-*)
```

Presets: `dev`, `release`, `asan` (ASan+UBSan; crash guard disabled), `xcode` (build/xcode/gamic.xcodeproj,
binaries in build/xcode/bin/Debug; agents should keep using `dev`).

## The verification loop — do this after every change

1. Build: `cmake --build --preset dev`. Fix all warnings in our code. Run `python3 tools/lint.py --fix`:
   the code must follow docs/CONVENTIONS.md (braces on their own lines, readable names,
   a comment on every API function); ctest's lint.* tests fail otherwise.
2. Run the relevant scenario headless. Last stdout line is a JSON summary (`result`, `failures`,
   `screenshots`). Exit codes: 0 pass, 1 expectation failed, 2 setup error, 3 game crashed.
3. For visual changes, **open the screenshot PNGs** under `out/` and look at them.
4. For behavior changes, add/extend a scenario in `assets/scenarios/` with `expect` assertions
   (use `"frame": N` to assert mid-run). Every scenario file is automatically a ctest.
5. Changed a scene/prefab? `gamic --validate --game <name>` reports bad component/field names.
   Added/changed an asset? `python3 tools/asset_pipeline.py manifest` (ctest `assets.pipeline` checks it).
   Changed WGSL? A running windowed engine hot-reloads it and logs compile errors with the file name.
   Screenshot scenarios compare against `tests/golden/` (`"golden"`); after an intended visual change,
   rerun with `--update-goldens`, look at the new PNGs, and commit them.
   UI/inspector changes: `{"cmd":"screenshot","window":true}` captures what the window shows.
6. `ctest --preset dev` before declaring done.

Live inspection (windowed or `--serve`): `tools/gamicctl.py status|get player|set ...|step 60|screenshot`.
Agents: `observe` (what's on screen), `game` commands (`g.commands()`: a game's QA verbs), `step_until`,
`save_state`/`load_state` (scenarios: `"from_state"`): jump to a state instead of playing up to it.
With the MCP server (`.mcp.json`) you get `gamic_run_scenario`, `gamic_serve`, `gamic_command`,
`gamic_screenshot` tools that return screenshots as images. See docs/DEBUG_SERVER.md.

## Layout

```
engine/include/gamic/game_api.h   C ABI between engine and games (the ONLY contract; + game_types.h, game_components.h)
engine/include/gamic/gamic.h      game-facing C++ layer: Game, GAMIC_COMPONENT/STATE/GAME (includes gamic_text.h:
                                  format/Input/UiAction, gamic_world.h, gamic_platform.h, gamic_view.h: View)
engine/include/gamic/game.h       lower-level helpers: GAMIC_REFLECT, Entity, gamic::Ecs, Rng, debug draw, aliases
engine/include/gamic/math.h       Vec2/Vec3/Quat/Mat4 (RH, +Y up, -Z forward, depth 0..1)
engine/include/gamic/ui.h         immediate-mode in-game UI (panels, labels, progress bars, buttons)
engine/shaders/*.wgsl              WGSL shaders, compiled by Dawn at load time (`#include "common.wgsl"` supported)
engine/src/app/        main loop + modes (app.cpp), API table (app_api), render systems (app_render),
                       debug commands / validate / record (app_debug)
engine/src/world/      ECS (world), reflection + migration (types), JSON (serialize)
engine/src/render/     WebGPU (Dawn) renderer: shadow pass, meshes, sprites, lines, UI text, screenshots
engine/src/assets/     path <-> handle registry, builtin meshes, glTF (cgltf), skinning + clips (skeleton)
engine/src/audio/      miniaudio playback (disabled headless)
engine/src/debug/      TCP debug server, ImGui inspector
engine/src/ui/         RmlUi documents (render/system bridges, data model, actions)
engine/src/fx/         particles + trails
engine/src/host/       game dylib loading, hot reload, crash guard
engine/src/{core,input,scenario}/  logging/args/timestep, action input, scenario format
games/testbed/src/testbed.cpp      3D test game  games/orbs/src/orbs.cpp   2D sample
cmake/Gamic.cmake      gamic_add_game / gamic_add_game_tests for game repos
assets/                config/ scenes/ prefabs/ scenarios/ textures/ models/ sounds/ materials/ shaders/ fonts/
tools/                 new_game.py (starts a game project), gamicctl.py, gamic_mcp.py, asset_pipeline.py, gen_placeholder_art.py, woff_to_ttf.py
docs/                  ARCHITECTURE, SCENES, SCENARIOS, MATERIALS, UI, DEBUG_SERVER, ROADMAP (planned engine work),
                       PORTING (how to port a game; when a feature goes into the engine)
```

## Writing game code

Include `<gamic/gamic.h>`. A game is one reflected state struct whose member functions are the
callbacks (`games/testbed/src/testbed.cpp` is the reference):

```cpp
struct Walker { float move_speed = 4.0f; };       // component: plain struct + defaults
GAMIC_COMPONENT(Walker, move_speed)

struct MyGame {
    int score = 0;                                   // state: plain fields
    void init(Game& g) { g.load_start_scene("scenes/mygame.json"); }      // optional
    void update(Game& g) {                                                // required
        g.each<Walker, Transform>([&](Entity, Walker& walker, Transform& transform) {
            Vec2 move = g.input.axis("move") * walker.move_speed;  // move_left/right/down/up actions
            transform.position.x += move.x * g.dt;
            if (g.input.pressed("jump")) g.play_sound("sounds/jump.wav");
        });
    }
    void render(View& v) const { v.text({12, 12}, format("score %d", score)); }  // optional
};
GAMIC_STATE(MyGame, score)
GAMIC_GAME(MyGame, "mygame", Walker)                 // name for --game, then the game's components
```

- Game state = the one struct; everything else lives in ECS components (listed in `GAMIC_GAME`).
  Reflected types are usable from scene JSON, visible in dumps, editable in the inspector/debug server.
- `GAMIC_COMPONENT` / `GAMIC_STATE` list field names; kinds come from the C++ types: f32/int/u32/u64/bool,
  Vec2/Vec3/Quat, GamicColor, GamicMesh/GamicTexture/GamicSound, `Entity`, `Rng`, char[N], fixed arrays.
  Enum fields: use `GAMIC_REFLECT(T, GAMIC_F(T, a), GAMIC_F_ENUM(T, mode, "a|b|c"))` instead.
- `Game` (init/update/on_reload): `tick`, `dt`, `input`, `get/has/add/remove/create/destroy/find/spawn`,
  `each<Ts...>`, `play_sound(path)`,
  `texture/mesh/sound(path)`, `read_text(path)` (asset data files), `seed()`, `ui()`, `log(fmt, ...)`. `View` (render): read-only `get/each`,
  `clear`, `text`, `rect`, `line`, `ui()`. Raw C API: `g.api()`; lower-level helpers live in `game.h`.
  Component pointers are invalidated by add/remove of that type or destroy — re-fetch after.
- Built-ins the engine simulates/renders: Transform, MeshRenderer, Sprite, Camera, DirectionalLight,
  Animator (skinned glTF clips, `fade` crossfades on clip change, `library` = clips from another glTF on the same rig; spring
  joints, morph targets via MeshRenderer.morph), Attachment (a mesh on another entity's joint), LimbIK (two-bone IK: a hand/foot to a target; `g.joint_position(e, joint)` = the animated pose),
  PostProcess, ParticleEmitter, Trail. No physics: games move things and test collisions
  themselves (testbed's `update_walkers`).
- Variable-size data (song samples, beat grids, generated levels) goes in **blobs**: engine-owned named
  arrays (`g.blob_alloc<T>(name, n)`, `g.blob<T>(name)`) that survive hot reload and are cleared on reset.
  `g.decode_audio(path, blob)` decodes WAV/MP3/FLAC into one.
- **Music clock** (rhythm games): `g.music_set(blob, channels, rate)`, `g.music_play(from)`,
  `g.music_time()`. Song time is derived from ticks (deterministic in scenarios); windowed, the engine
  keeps the audible song aligned with it. Dumps show `/music/{playing,time,duration}` and `/blobs/<name>`.
- **Timestamped input**: `g.input.events()` gives this tick's pointer/touch and action events with
  sub-tick `time` and `music_time` (when it happened, even if delivered late after a hitch). Use it
  when the exact moment matters (judging, swipes); `pressed`/`down` otherwise.
- **Look**: materials (game WGSL + JSON render state), `MeshRenderer.order/params`, `PostProcess` (bloom,
  sRGB, post shader), `ParticleEmitter`, `Trail`, meshes from code (`gamic/meshes.h` + `g.create_mesh`),
  textures painted from code (`g.create_texture(name, w, h, rgba)`, `g.update_texture` a rectangle: maps, minimaps; `testbed_painted_texture`), screen quads and TrueType text in render (`v.image(..., nearest = true)` / `GAMIC_QUAD_NEAREST`: pixel art scaled up stays
  hard-edged; the default is linear, for glows). Read docs/MATERIALS.md before writing shaders.
- **Optional parts** (README "Optional parts"): voice (`GAMIC_WITH_VOICE`) and platform services (`GAMIC_WITH_SERVICES`) are off
  in game repos until the game sets them ON before `add_subdirectory(gamic)`; UI documents (`GAMIC_WITH_RMLUI`) are on. This repo has all on.
  Changed one of those modules? Also build it off: `cmake --preset dev -B build/off -DGAMIC_WITH_VOICE=OFF -DGAMIC_WITH_SERVICES=OFF -DGAMIC_WITH_RMLUI=OFF && cmake --build build/off`.
- **Platform**: `g.open_file_dialog("Audio", "mp3;wav;flac")` + `g.take_picked_file()` (also files dropped
  on the window; scenarios: `{"frame": N, "pick_file": "path"}`), `g.save/load(name, pod)` (headless:
  in-memory, starts empty), `g.haptic(...)`, `g.language()` / `g.set_language(lang)` / `g.tr(text)` (string tables in `assets/i18n/<lang>.json`, English text ->
  translation; UI documents' static text is translated too; display.json `"fallback_fonts"` for CJK glyphs; scenario `"locale"`),
  `g.local_time()` (calendar date/clock for daily challenges: real local time windowed,
  scenario `"clock"` headless; advances with sim time, so deterministic). WebSockets: `g.ws_open(url)`, `ws_status`, `ws_send`, `ws_receive`
  (text; Apple + browser backends; scenarios that use them set `"realtime": true`). Platform services (shipping apps;
  all async, polled; simulated headless via scenario `"services"`): ads (`g.ads_start()`, `ads_state`, `ad_load/show`,
  `ad_take_result`; AdMob on iOS with the game's SDK copy, GAMIC_ADMOB_SDK_DIR), game services (`g.gs_sign_in()`,
  `gs_submit`, `gs_unlock`, `gs_show`: Game Center), the cloud store (`g.cloud_set/get`, `cloud_changes`: iCloud), reminders
  (`g.notify_request()`, `notify_schedule(id, title, body, yyyymmdd, hhmm)`, `notify_cancel(prefix)`) and
  `g.read_app_file(name)` (an earlier version's save, for import); `testbed_services`. Voice input: `g.speech_start(lang)`,
  `g.speech_results()` each tick (interim + final, up to 5 alternatives), `speech_status`, `speech_stop`
  (SFSpeechRecognizer / browser SpeechRecognition; headless simulates it: scenario `{"speech": [...]}`);
  loudness: `g.mic_open()`, `g.mic_level()` (0..1, -1 closed; scenario `{"mic_level": x}`). Generated audio
  (procedural voices): `g.play_samples(floats, channels, rate, volume, pan)`. Background music: `g.bgm_play(blob, channels, rate,
  volume, fade)` loops a PCM blob and crossfades from the current track ("" fades out). Graphics quality (a settings menu): `g.set_graphics({msaa 1|4, resolution 0.5..1 (the 3D scene only: UI stays sharp), shadows 0..3})`,
  `g.graphics()`; the scene renders with reversed-Z depth (no z-fighting far away). UI text size (accessibility): `g.ui_text_scale(0.75..1.5)`. Gamepad menus: `g.ui_navigate(Game::Nav::...)` (docs/UI.md). In render, `v.ui_rect("#id")` aligns drawing with UI layout. `v.world_to_screen(p)` puts HUD drawing over a world point (labels, bubbles).
- Prefer data in scenes/prefabs (tuning values in components) over constants in code.
- Screens and menus: RmlUi documents in `assets/ui/` (HTML/CSS-like, bound to the state, enter / leave transitions via `.ui-enter` / `.ui-leave` and `data-attr-show`, clicks ->
  `g.ui_actions()`, scenarios click `"#id"`). Read docs/UI.md (incl. RmlUi vs browser CSS).
- HUD / in-world UI: write ONE layout method taking `const ui::Ui&`; call it with `g.ui()` in update (buttons
  return clicks) and `v.ui()` in render (draws). Pointer input is per-tick and scriptable
  (`{"frame": N, "pointer": [x, y], "down": true}`), so UI is testable.

## Hot reload rules

The engine owns game state and the world and keeps them across reloads.
- **Layouts migrate automatically** (matching field name + type are kept; new fields get defaults;
  the log lists every change). No version numbers to bump.
- State/components must be trivially copyable: no `std::string`/`std::vector`/pointers/virtuals.
  Use fixed arrays, `GamicEntity`, and asset handles. No pointers into the dylib (string literals!).
- No mutable globals/statics in game code — they reset on reload.
- `update` must be deterministic: only `g.dt`/`g.time`/`g.tick`, input via `g.input`, `gamic::Rng`
  stored in state. Never wall-clock time or `rand()`.
- `render` must not mutate simulation state. Components render automatically; `render` is for HUD
  (`draw_text`, `draw_rect`) and `debug_line`.
- Changing `game_api.h` → bump `GAMIC_ENGINE_API_VERSION` and rebuild everything.

## Conventions

- **Read docs/CONVENTIONS.md before writing code** (engine and games): Allman braces on every `if`/loop,
  descriptive short names (no `e`, `t`, `cc`), a
  comment on every API function. Enforced by `tools/lint.py` (clang-format + clang-tidy; ctest `lint.*`).
  Renaming locals: `tools/rename.py` (libclang, exact).
- C++20, engine code in `namespace gamic`, one module per folder.
- Errors must be actionable: say what failed, where, and list valid alternatives.
- Engine logging: `GAMIC_INFO/WARN/ERROR("category", fmt, ...)`. Game: `gamic::logf(api, level, ...)`.
- Input is action-based (`assets/config/input.json`); never read raw keys in game code. Gamepads bind there too
  (`"Pad:A"`, `"Pad:LeftStickUp"`, `"Pad:RT"`...); analog sticks/triggers: `g.input.gamepad()` (its `last_used` says whether to show the pad's prompts). `"Gesture:Back"`:
  the back swipe (a drag in from the left edge, with an engine-drawn indicator; on Android the system back
  button / gesture) presses that action — bind it with the game's back key (`testbed_back_swipe`).
- Screen size: read `g.width`/`g.height` (virtual px), never assume 1280x720 — with
  `assets/config/display.json` `{"fit": "short_side"}` it follows the window (portrait phones). Pixel art:
  `{"fit": "integer", "resolution": [384, 216], "pixel_text": true}` (whole-number zoom, crisp TTF text); `"pixel_ui": true`
  keeps pixel-art images in UI documents hard-edged (RCSS `@spritesheet` cells).
- Third-party deps are pinned in `cmake/Dependencies.cmake` only.
- Porting a game from another engine? Follow docs/PORTING.md: upgrade the engine where the port needs it,
  pull general features in (with a testbed scenario), keep game rules in the game repo.

## Don't

- Don't add game-specific code to the engine; a feature belongs here only once a game needs it, and
  then it gets a testbed scenario.
- Don't link engine code into a game target — go through `GamicEngineAPI`.
- Don't commit `build/` or `out/`.
