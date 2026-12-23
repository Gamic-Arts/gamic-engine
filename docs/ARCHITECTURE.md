# Architecture

## Process model

```
gamic (executable)                                   libgame_<name>.dylib (hot reloaded)
├─ App: windowed | headless scenario | serve | validate   └─ gamic_get_game_exports()
├─ World: sparse-set ECS of reflected POD components          state_type (reflected struct)
├─ Serializer: JSON <-> fields/components/scenes/dumps        components[] (reflected structs)
├─ Assets: path <-> handle (textures, meshes, sounds)         init / on_reload / update / render
├─ Renderer (WebGPU/Dawn): shadow + main pass -> offscreen target -> window / PNG
├─ Audio (miniaudio) · DebugServer (TCP JSON lines) · Inspector (ImGui)
└─ GameModule: dlopen copy, reload on change, crash guard
```

The only contract is `engine/include/gamic/game_api.h`: plain C structs and function pointers,
versioned with `GAMIC_ENGINE_API_VERSION`. Games link nothing from the engine.

Game code doesn't use that C API directly. `gamic/gamic.h` is a header-only C++ layer compiled into
the game: `GAMIC_GAME` generates the exports from the state struct's `init`/`update`/`render`/
`on_reload` methods (detected at compile time; missing optional ones become no-ops), and wraps each
call in a `Game` or read-only `View` context over the API table. `game.h` holds the lower-level
pieces it builds on (reflection macros, `Entity`, `Ecs`, `Rng`). `gamic.h` is split by area into
`gamic_text.h` (format, `Input`, `UiAction`), `gamic_world.h` (world access shared by `Game` and `View`),
`gamic_platform.h` (sockets, saves, platform services, speech, mic) and `gamic_view.h` (`View`); games still
include only `gamic.h`. Likewise `game_api.h` includes `game_types.h` (basic types, reflection) and
`game_components.h` (built-in components).

## Engine and game repos

This repo builds the engine (`gamic` executable + `gamic_engine` library), its sample games and
tests. A game repo includes it with `add_subdirectory(gamic)` (git submodule) and uses
`cmake/Gamic.cmake`: `gamic_add_game` builds `libgame_<name>.dylib` into `<build>/bin` next to
`gamic`, and `gamic_add_game_tests` registers scenario, validation, determinism and asset tests for
the project's `assets/`, and lint tests that hold the game's code to docs/CONVENTIONS.md. `GAMIC_ASSET_DIR` (default `${CMAKE_SOURCE_DIR}/assets`) and
`GAMIC_DEFAULT_GAME` are compiled into the executable, so the top-level project decides both.

## Reflection and the ECS

Every piece of persistent data is described by a `GamicTypeDesc` (name, size, fields with type +
offset, default instance). Games declare it with `GAMIC_COMPONENT`/`GAMIC_STATE` (field names only) or `GAMIC_REFLECT`; built-in components are declared
the same way in `game.h`. The engine deep-copies descriptors into `TypeInfo` (dylib pointers die
on unload) and uses them for:

- **storage**: `World` keeps one byte pool per component type (sparse set, swap-remove)
- **scenes/prefabs**: JSON objects map to fields by name, with type-aware parsing (enum names,
  `"#rrggbb"`, `{"euler": [...]}`, asset paths, entity names with forward references)
- **dumps**: the same JSON shape, consumed by scenario `expect`, the debug server and MCP
- **migration**: on hot reload, if a type's layout hash changed, every instance (and the game
  state) is rebuilt field-by-field: same name + type ⇒ copied, otherwise default + log note
- **inspector**: generic field editors per type

## Tick

```
snapshot transforms (for interpolation) -> actions.step(raw input) -> record
-> game.update -> animators -> particles and trails
```
Fixed 60 Hz. Rendering interpolates Transform between the last two ticks (`alpha`). Determinism:
fixed dt, seeded `Rng` in state, ordered iteration everywhere (entity index order). Covered by ctest
`determinism.*` (byte-identical dumps across runs).

## Rendering

Games lay out in virtual pixels (`g.width`/`g.height`, from `display.json`'s fit mode). The display image is
that size times the window's pixel density (2x on a Retina Mac, 3x on most phones), so text and UI are
sharp. The graphics resolution (`set_graphics({resolution})`, 0.5..1) shrinks only the 3D scene's targets
(scene, depth, MSAA, bloom); the last post pass scales the scene up into the display image, and the UI
draws at full density over it. Passes:
1. **shadow**: depth-only, orthographic light frustum around the camera focus, texel-snapped
2. **scene** (RGBA16F, HDR): meshes — built-in lit (Lambert + Blinn spec + hemispheric ambient +
   3×3 PCF + exp² fog) or game WGSL materials — sorted by `order` and batched into instanced draws
   (per-instance data in a storage buffer); world sprites; debug lines; particles and trails
3. **post** into the display image (RGBA8, full size; the scene is upscaled here): optional bloom (threshold prefilter, 13-tap downsample
   chain, tent upsample), composite (+ optional sRGB encoding), optional game post shader
4. **UI**: screen-space rects, text (debug font or FreeType TrueType atlas), additive quads, then
   RmlUi documents
5. readback of the display image to PNG (screenshots) and/or letterboxed blit to the swapchain;
   ImGui draws on the swapchain afterward so it never appears in screenshots.
Materials and post shaders: docs/MATERIALS.md.

The renderer is written against **WebGPU** (`webgpu_cpp.h`) and runs on **Dawn**, Chrome's
implementation: Metal on Apple, Vulkan/D3D12 elsewhere, and the browser's own WebGPU on the web
(`emdawnwebgpu`). Dawn is a pinned prebuilt release (`cmake/Dependencies.cmake`). SDL3 still owns the
window; the surface is created from SDL's Metal layer.

Shaders are **WGSL** (`engine/shaders/*.wgsl`), read at startup and compiled by Dawn, so there is no
shader build step. A loader expands `#include "file"` lines (shared structs live in `common.wgsl`).
Uniforms use dynamic-offset uniform buffers (256-byte slots per draw) because WebGPU has no push
constants. Shader files hot-reload in windowed mode; a failed compile or pipeline build logs the
error with the file name and keeps the previous pipelines (at startup it is fatal).

Screenshots are regression-tested: scenario screenshots name a `golden` PNG in `tests/golden/` and
fail when the mean per-channel difference or the share of changed pixels exceeds a tolerance; a
`.diff.png` next to the screenshot marks changed pixels red.

## Blobs and the music clock

**Blobs** are engine-owned byte buffers by name (`blob_alloc/get/free`) for variable-size data the
fixed-size reflected state can't hold: decoded songs (`decode_audio`, WAV/MP3/FLAC via miniaudio),
beat grids, generated levels. Like the state they survive hot reload; `init`/reset clears them. Dumps
list their sizes (`/blobs/<name>`), not contents.

**Music** is one song (float PCM in a blob) whose position is the game's clock. `music_time()` is
derived from ticks since `music_play` (`from + (tick - start_tick) * dt`), so the simulation is
deterministic and scenarios can assert beat-exact behavior headless. With an audio device,
`Music::sync` runs each rendered frame: playback starts ahead by the device's output latency so what
the player hears matches the clock, small drift is corrected by nudging pitch (±2%), large drift
(> 80 ms) by seeking; `/music/drift_ms` and `/music/resyncs` in the dump show how well it holds.
Engine pause (P) holds the audio. `View::music_time()` interpolates like transforms.

## UI documents

`engine/src/ui` hosts RmlUi: a render bridge (retained geometry in the renderer, premultiplied
alpha, scissor, transforms; drawn after the immediate-mode UI), a system bridge (sim-time clock,
log), the game state as the "game" data model (scalar fields via reflection, two-way), and
`action(...)` events queued for the tick. The context is updated inside `tick()` from the per-tick
pointer (before the game's update) and again after it (bindings), so UI behavior is deterministic.
See docs/UI.md.

## Timestamped input

Besides per-tick action/pointer state, each tick gets the input events that happened during it
(`input_events`): pointer/touch down/move/up and action down/up, each with the simulation time it
happened at (sub-tick) and the song position then. Windowed, SDL event timestamps are mapped to
simulation time (anchored at the end of each frame's ticks); tick k receives events with
`time < (k+1)·dt`. Scenarios can place events at exact times and deliver them late (`deliver_frame`)
to prove a game judges by timestamp rather than by the tick that saw the event.

## Skeletal animation

Skinned glTF files (JOINTS_0/WEIGHTS_0 + a skin) load into a `Skeleton`: joints, inverse bind
matrices, and clips with linear, step or cubic channels. The `Animator` component (clip, time,
speed, loop, playing, fade) is advanced by the engine every tick, so it's deterministic and dumpable;
a clip change with `fade` > 0 keeps the old clip running as `fading` and blends local joint poses by `blend`.
`Animator.library` plays clips from another skinned glTF: `Assets::clip_source` retargets its channels onto the
mesh's joints by name once and caches them.
Rendering evaluates the pose on the CPU (≤ 128 joints; spring joints from glTF extras `gamic_spring` swing after the clip) and skins on the GPU (`mesh_skinned`,
`shadow_skinned`).

## In-game UI

`engine/include/gamic/ui.h` is header-only immediate-mode UI on top of `draw_rect`/`draw_text`,
`measure_text` and the per-tick pointer. The same layout function runs in update (input mode: hit
tests) and render (draw mode), so clicks are deterministic and scenario-testable. UI renders into
the game image (it shows up in screenshots). The ImGui inspector draws only on the window.

## Asset pipeline

`tools/asset_pipeline.py` validates PNG, glTF (accessor bounds, joint limits, animation targets),
WAV and JSON references, flags orphan assets, and maintains `assets/manifest.json`. The manifest
lists every asset with its metadata (sizes, vertex counts, joints, clip durations, sound length) so
agents can see what's available without opening binaries.

## Physics

There is none: games move their own characters and test their own collisions (boxes, circles, tiles), as
every Gamic game so far does. Jolt was built in until API version 37 and was removed because no game used
it. A game that needs rigid bodies can link a physics library into its own dylib; keep in mind that such a
library's state isn't reflected, so it has to be rebuilt from components after a hot reload.

## UI transitions and scrolling

`ui_transitions.cpp` gives documents and `data-attr-show` pop-ups enter / leave animations from RCSS:
shown, an element starts from its `.ui-enter` style and its `transition` animates it to its own; hidden,
it gets `.ui-leave`, ignores the pointer and stays drawn until the transitions that class changes have
run. `ui_scroll.cpp` does touch drag scrolling on both axes (slop in points, iOS deceleration, a
critically damped rubber-band spring). Both run on simulation time. See docs/UI.md.

## Platforms and shipping builds

Development runs on macOS (`dev` preset): `gamic` loads the game dylib with hot reload, the crash
guard, the debug server and the inspector. Shipping presets (`GAMIC_SHIPPING`: `ship-mac`, `ios`,
`ios-sim`, `android`, `web`) link the game and the engine into one app (`gamic_add_shipping_app`,
`engine/src/ship_main.cpp`) with the assets bundled: a `.app` on macOS/iOS, an `.apk` on Android
(`cmake/GamicAndroid.cmake`), `.html` + `.wasm` + `.data` in the browser (Emscripten with the browser's
own WebGPU via `emdawnwebgpu`). Shipping builds have no hot reload and no crash guard.

`engine/src/platform/` holds per-platform code behind one interface each: haptics, file dialogs, saves,
and the platform services (ads via AdMob, Game Center, iCloud key-value store, local notifications), with
`_none` fallbacks; headless runs simulate the services from the scenario. `net/` (WebSockets: Apple and
browser backends) and `voice/` (speech recognition, mic level) follow the same pattern.

Optional parts (README "Optional parts") are CMake options, because the API table refers to every function
and so the linker can't drop a feature by itself: `GAMIC_WITH_VOICE` and `GAMIC_WITH_SERVICES` leave out the
platform backends and report the calls as missing (`voice/*.cpp`, `platform/services.cpp`),
`GAMIC_WITH_RMLUI` swaps `ui/` for `ui/ui_none.cpp`, and shipping builds swap the inspector for
`debug/inspector_none.cpp`. A new method of `UiSystem` or `Inspector` needs its counterpart there. Shipped
apps are linked with dead-code stripping; on Android `cmake/android/exports.map` lists what stays exported.

## Hot reload

1. `GameModule::poll_reload` checks the dylib mtime every 200 ms and waits until it's 300 ms old.
2. It copies to `$TMPDIR/gamic-hot-reload/<name>_<pid>_<gen>.dylib` and `dlopen`s (no dyld cache issues).
3. Types re-registered → automatic migration; `on_reload` called.
4. All game calls run under a signal-based crash guard; a crash pauses the game with an overlay
   until the next successful reload.

## Known limits / next steps

- Windows/Linux (Vulkan/D3D12) are not built yet. Dawn covers them (pin those packages in
  `cmake/Dependencies.cmake`); the platform-specific engine code is the POSIX debug socket, `dlopen`
  hot reload, the signal crash guard and the surface: port those for other platforms.
- No transform hierarchy (`Attachment` covers meshes on joints) or texture tiling yet; add when a game needs them.
- Android platform services (ads, game services, cloud store) are stubs: only Apple backends exist.
- Planned work (transform hierarchy, threading) is tracked in [ROADMAP](ROADMAP.md).
- glTF loader merges all triangle primitives into one mesh (materials ignored; use MeshRenderer).
