# Roadmap

Planned engine work, in rough priority order. Per the engine rule, each item lands once a game
needs it, together with a testbed scenario that exercises it.

## Live Wire port (mobile + web)

**Goal:** run Live Wire (today a three.js + Capacitor game in `../vibe-wire`) on Gamic, on Mac, iPhone
and the web, at parity with the original. It's the game that drives the engine's platform, music,
rendering and UI work below.

**Decisions:**
- **Renderer on WebGPU via Dawn** (`webgpu.h`), replacing SDL's GPU API: one renderer for Metal,
  Vulkan, D3D12 and the browser (`emdawnwebgpu`). SDL3 stays as the platform layer (window, input,
  touch, lifecycle). Shaders are WGSL (the prebuilt Tint can't read SPIR-V, and WGSL is what the browser
  needs anyway): Dawn compiles them at load time, so there is no shader toolchain or build step.
- **Screens and menus in RmlUi** (HTML/CSS subset, MIT): markup + styles in `assets/ui/`, bound to
  reflected state, clicks queued as actions handled in `update`. Immediate-mode `gamic::ui` stays for
  HUD and in-world UI.
- **New game repo `live-wire`** (sibling folder, `gamic/` submodule, like arena). `vibe-wire` keeps
  shipping and is the reference: export golden data from it (analyzer output for the demo track,
  levels for fixed seeds, screenshots at fixed song times) and prove each ported piece against it.

**Steps** (1 and 2 are independent and can run in parallel; 3-5 are engine; 6-8 need them):

1. **Dawn renderer (engine).** ✅ Done: pinned prebuilt Dawn, renderer on `webgpu_cpp.h`, WGSL shaders
   with hot reload, golden-image screenshot tests (output matched the old renderer pixel for pixel).
   *Done when* every testbed/orbs scenario passes and screenshots match today's within tolerance.
   Arena then bumps its submodule and re-runs its tests.
2. **Port the pure logic (game repo).** `analyze.ts` (STFT, tempo, beat tracking, sections, envelopes),
   `generate.ts`, the seeded RNG and `sim.ts` -> C++, using doubles and the same RNG so a seed gives
   the same level. *Done when* output matches the golden data and the bot clears every difficulty in
   a headless scenario.
3. **Music as the clock (engine).** ✅ Done: blobs (`blob_alloc/get/free`), `decode_audio`
   (WAV/MP3/FLAC), music API with a tick-derived clock and latency/drift-compensated playback
   (measured ±8 ms, no resyncs), `testbed_music` scenario. Decided against a background-job API for
   now: analysis of a 2-minute song takes ~0.4 s in release (~1 s debug), done once behind an
   "Analyzing" screen keeps it deterministic. Original plan: Streamed MP3 playback with play/seek/position and output-latency
   compensation; in headless runs the song clock advances exactly with the tick (deterministic);
   scenario `"song"` field; decoded-PCM access + a background job for analysis; engine-owned buffers
   that survive hot reload (beat grid, envelopes) so game state stays plain data. *Done when* a
   testbed scenario plays, seeks and asserts on beat times.
4. **Timestamped input (engine).** ✅ Done: `input_events` (pointer/touch/action with sub-tick `time`
   and `music_time`; windowed SDL timestamps mapped to sim time), scenario `time`/`deliver_frame`/`move`,
   `testbed_input_timing` scenario. Original plan: Pointer/touch events with sub-tick timestamps so games can sub-step
   (Live Wire uses 240 Hz) without losing swipes; scenarios script swipes at song times. *Done when*
   a scenario with dropped ticks still registers every swipe (the "12 fps + 0.7 s hitches" test).
5. **Rendering features (engine).** ✅ Done: game WGSL materials (JSON render state, hot reload, errors
   with game-file line numbers), automatic instancing (storage-buffer instance data, `order`), meshes
   from code (`create_mesh`, `gamic/meshes.h`), HDR scene + bloom + composite/sRGB + game post shader,
   `ParticleEmitter`/`Trail` (deterministic), additive screen quads, FreeType text (`load_font`,
   `ui::Style::font`), `testbed_fx` golden. Original plan: Runtime-created/updated meshes and instancing; per-material
   game-supplied shaders with parameters; additive blending; a post chain (engine bloom + game passes
   such as chromatic aberration, grain, glitch); deterministic particle and trail components;
   TrueType fonts (FreeType) for UI and text. Each gets a testbed scenario with a screenshot.
6. **RmlUi integration (engine).** ✅ Done: RmlUi 6.3 on our FreeType + renderer (retained geometry,
   premultiplied alpha, scissor, transforms), state as the "game" data model, `action(...)` clicks ->
   `ui_actions()`, deterministic (tick-driven, sim-time clock), scenario `click: "#id"`, dump
   `/ui/...`, `--validate` loads documents, hot reload, docs/UI.md, `testbed_menu` golden.
   Original plan: Render interface on our renderer; documents and styles in
   `assets/ui/` with hot reload; automatic data models from reflection; `g.ui_actions()` queue
   consumed in `update`; scenarios click by element (`{"frame": N, "click": "#play"}`) and assert on
   element visibility; `--validate` reports bad bindings, unknown actions and RmlUi warnings; a doc
   on RmlUi's differences from browser HTML/CSS. *Done when* a testbed menu is driven entirely by a
   scenario.
7. **Port visuals, gameplay and UI (game repo).** ✅ Done: every pipe/ball/sky/grid/skyline/gate/FX
   shader ported to game WGSL materials, camera rig, HUD + judgement popups, menus/ready/pause/results
   in RML/RCSS, save data, file picker + drag-and-drop, haptics. Autoplay clears the demo song
   (203/203 perfect, rank S); `livewire_flow`/`livewire_autoplay` goldens; frames at fixed song times
   line up with the three.js build (bloom now uses luminance and UnrealBloomPass-calibrated strength).
   Original plan: Pipes (electric static shader, draw-in), ball and
   trail, sky, grid with beat shockwaves, skyline, gates, camera rig, FX, HUD (immediate mode); menus
   (`index.html` + `styles.css` -> RML/RCSS); platform services: save data for settings, MP3 file
   picker (SDL dialog / iOS document picker / web file input), haptics hook. *Done when* screenshots
   at fixed song times line up with the three.js version.
8. **Shipping builds (engine + game).** ✅ Done for Mac, iOS (simulator) and the web; Android later.
   `GAMIC_SHIPPING` builds each game as an app with the game linked in and assets bundled (presets
   ship-mac, ios-sim, ios, web). Live Wire runs on the iOS simulator in portrait (touch, audio,
   safe area) and in the browser (Emscripten + emdawnwebgpu, browser-driven loop, Web Audio), and
   the shipping macOS app passes the same scenarios and goldens. Engine work it needed: window-
   following virtual resolution, safe-area insets (API v8), in-shader shadow compares, RmlUi arrays.
   On a physical iPhone 17 Pro Max (A19 Pro, `ios` preset signed with the team's development
   profile) it launches in portrait at 720x1564 with 48 kHz audio; the first run showed iOS killing
   the GPU device when the phone locked, so the engine now holds ticks, GPU work and the song while
   the app is in the background. Still to do: play-test on the phone (lock/unlock mid-song), mobile
   browsers, Android. Original plan: Game statically linked, no dylib or dev tooling. iOS first
   (Dawn on Metal, playback audio session), then web (Emscripten, `emdawnwebgpu`, miniaudio Web Audio,
   browser-driven main loop), Android later. *Done when* Live Wire runs on Mac, iPhone and in a
   browser, and the same scenarios pass on desktop.

**Risks:** Dawn build setup and parity (1); floating-point drift in the analyzer (2); per-device
audio latency (3); effects cost on phones (5); RmlUi's CSS subset vs what agents expect (6);
matching the three.js look (7); browser audio autoplay policies and asset loading on the web (8).

## Transform hierarchy

**Today:** `Transform` is always in world space. There is no parent/child relationship, so attached
objects (a weapon in a hand, a turret on a vehicle, UI anchored to an entity) have to be moved by
game code every tick.

**Likely shape:**
- A `Parent` component (`GAMIC_F_ENTITY parent`) and a local-space `Transform`; the engine computes
  a world matrix per tick in parent-before-child order (keep iteration deterministic).
- Scene/prefab JSON: `"parent": "<entity name>"` (forward references already work for entity fields);
  prefab instances spawn as a subtree.
- Destroying a parent destroys (or detaches) its children — decide and document.
- Attachment to skeleton joints (`Animator`) as a follow-up: parent = entity + joint index.

**Open questions:**
- Physics: Jolt bodies live in world space. Dynamic bodies under a parent probably detach (or are
  disallowed); kinematic/static children follow the parent's world transform.
- Interpolation: interpolate local transforms, then compose, so children don't jitter.
- Dumps/inspector: show local values, plus a computed world position for scenario `expect`.

**Done when:** a testbed scenario attaches a child to a moving parent and asserts the child's world
position at specific frames; `determinism.*` still passes.

## Threading beyond the single-threaded simulation

**Today:** everything runs on one thread — `update`, Jolt (`JobSystemSingleThreaded` in
`engine/src/physics/physics.cpp`), render submission, asset loading. That is the price of the
byte-identical determinism tests, and it is fine at current scale.

**Options, cheapest first:**
1. **Multithreaded Jolt.** Jolt documents its simulation as deterministic regardless of thread
   count when the API calls happen in the same order. Swap in `JobSystemThreadPool`, keep the
   ECS<->Jolt sync single-threaded and ordered, and let `determinism.*` prove it.
2. **Async asset loading.** Decode PNG/glTF/WAV on worker threads; handles stay valid and resolve
   to a placeholder until ready. Headless scenarios should wait for loads so results stay
   deterministic.
3. **Render thread.** After each tick, copy what rendering needs (interpolated transforms, mesh,
   sprite, UI and debug-draw lists) into a frame snapshot that a render thread consumes. The
   simulation never waits on the GPU.
4. **Parallel game systems.** Only if a game needs it; it would require an API for jobs with
   declared component reads/writes. Deterministic ordering is the hard part.

**Constraints to keep:** fixed 60 Hz tick, ordered iteration, `render` never mutates simulation
state, crash guard still covers every game call, hot reload never races a worker thread.

**Done when:** each step lands with `ctest --preset dev` green, including `determinism.*`, and a
measured speedup in a stress scene (add one to testbed if needed).
