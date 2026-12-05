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
8. **Shipping builds (engine + game).** ✅ Done for Mac, iOS, the web and Android (`android` preset).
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

## Robin Rogue port (iOS, web, Android)

**Goal:** run Robin Rogue (today a native iOS game in `../vibe-robin-rogue`: SwiftUI + SpriteKit,
~16k lines of Swift, 229 PNGs, 7 languages) on Gamic, so it can ship on iOS, the web and Android
from one codebase, with headless scenarios and agent tooling. The Swift version stays the
reference until the port reaches parity.

**Why it fits:** `Battle/Battle.swift` is already an authoritative, Foundation-only combat sim that
emits events for the renderer (maps onto `update()` + `render()`); the game already has a headless
balance simulator and `-autopilot` / `-autorun` modes (they become scenarios); the art is 2D pixel
sprites from atlases (`Sprite` already supports sub-rects and nearest filtering).

**Decisions:**
- **Seeded RNG in the Swift version first.** It calls `Double.random` / `randomElement()` unseeded;
  add a seedable generator there and export golden data (battle traces, generated maps, loot for
  fixed seeds) to prove the C++ port, as Live Wire did. Balance stats (win rate per class over
  hundreds of runs) are the second check.
- **New game repo `robin-rogue`** (sibling folder, `gamic/` submodule), like live-wire.
- **Platform services through a generic native-plugin hook**, not engine code: the game's iOS target
  registers Objective-C++ handlers (AdMob + ATT/UMP consent, Game Center, iCloud key-value saves,
  StoreKit, notifications) that game code calls through the API; web and Android supply their own
  or none.

**Status (2026-11-30):** the game repo is `Gamic-Arts/robin-rogue-gamic` (`../gamic-robin-rogue`). Steps 2, 4 and 5
are done, audio and saves too, all six languages, and it ships on iOS devices and Android (arm64 APK). Parity was
checked with the balance simulator rather than golden traces (step 1 not done). Engine work it needed: `"pixel_ui"`
and `GAMIC_QUAD_NEAREST`, `local_time`, `bgm_play`, languages (`set_language` / `tr`, UI translation, `%d` matching,
CJK fallback fonts), Android shipping builds (NDK + Dawn Vulkan, APK without Gradle), device haptics, app icons, UI
binding and show performance, the 3x+ render scale clamp, Xcode device bundling. Left: platform services (step 6,
needs the game's accounts), RmlUi gradients/shadows, release signing/stores. See the game's docs/PORT.md.

**Steps:**

1. **Golden data from the Swift version (reference repo).** Seeded RNG, exporters for battle event
   traces, maps, items, talents/relic offers. *Done when* a fixed seed reproduces the same run twice.
2. ✅ **Port the logic (game repo).** `Battle/`, `Data/`, `Model/` (~7k lines) -> C++ as a pure library:
   Swift enums with payloads -> tagged structs, delayed `[weak self]` closures -> timers in state, run
   / inventory / map -> fixed caps and blobs. *Done when* it matches the golden data and the balance
   stats, and autopilot clears runs headless for every class.
3. **Engine features**, each with a testbed scenario:
   - ✅ sound effects played from PCM blobs (`play_samples`) and music crossfade between tracks (`bgm_play`, `testbed_bgm`);
   - outlined text (damage numbers) in `draw_text_font`;
   - RmlUi gradients, `box-shadow` and blur (render-interface shaders + offscreen layers; the screens
     use 19 gradients, 37 shadows, 7 blurs);
   - ✅ touch drag/momentum scrolling in RmlUi containers (13 scroll views): `ui/ui_scroll.cpp`, `testbed_ui_scroll`;
   - ✅ localization: string tables, RML bindings, CJK font fallback (`set_language` / `tr`, `testbed_i18n`);
   - the native-plugin hook (see Decisions).
   A small tween/action system (scale/move/fade sequences) starts game-side and moves into the
   engine only if a second game needs it.
4. ✅ **Battle scene (game repo).** Sprites, particles, tweens, hit-stop / slow-mo (deterministic, in
   state), camera trauma and punch zoom, floating numbers, ultimates, act backdrops. *Done when*
   screenshots at fixed battle times line up with the SpriteKit version.
5. ✅ (all but Codex, Settings, Daily card, coach tips) **Screens (game repo).** The 11 SwiftUI screens -> RML/RCSS (title, class select, map, nodes,
   rewards, inventory, Hearth, Codex, run end, battle HUD), `TimelineView` animations -> RCSS
   animations. *Done when* scenarios drive a full run through every screen.
6. (audio ✅, saves ✅ new format) **Audio, platform services, saves.** Port the chiptune composer and SFX synth; ads, Game Center,
   iCloud, notifications through the plugin hook; read the existing `Codable` profile (UserDefaults
   / iCloud) so current players keep their progress.
7. **Shipping builds.** iOS (replacing or alongside the App Store app), web, Android.

**Risks:** the volume of UI (4.6k lines of SwiftUI) and the RmlUi features it needs (3); seven
languages incl. Japanese and Korean (3); the AdMob SDK and consent flow in the CMake-generated Xcode
project (6); migrating live players' saves (6); feel parity of SpriteKit's hit-stop/tween-heavy
combat (4). Rough size: 1.5-2x the Live Wire port (lighter rendering, more content, UI and platform).

## MaidWF port (browser co-op, 3D)

**Goal (exploratory):** decide whether MaidWF (`../maidwf`, a Unity URP first-person co-op cafe game
for 1-8 players in the browser, multiplayer relayed by the Cloudflare Worker in `web/worker`) should
move to Gamic for download size, load time, agent tooling and owning the stack. Unlike Live Wire
and Robin Rogue, this needs Gamic to grow into a general 3D engine, so it is staged so that each
stage pays off on its own and the decision comes after a vertical slice.

**Size:** ~105k lines of runtime C# (`Scripts/Game` 83k, of which ~30k are engine-free sim; UI 16.5k;
input/net/platform/dev 3.4k), editor world builders 13.9k, tests 31.9k, 21 URP shaders, 1.2 GB of art
(858 prefabs, 750 materials, 12 scenes, 8 VRM characters, 71 clips). Rough effort: 8-15x Live Wire,
mostly engine work.

**What already fits:** the sim (CafeSim, CafeRules, CafeNav, Kit cores) compiles without Unity in
`tests/Sim` (a small UnityEngine shim, `dotnet test`); determinism and replay already exist, so
replays are the golden data; ~1,000 tunables are JSON; host-authoritative state maps onto Gamic's
plain-data snapshots; the Worker's room protocol (`room.ts`) is engine-neutral and can stay.

**Engine gaps it would close** (each with a testbed scenario, only as the stages below need them):
- **Networking:** WebSocket client (browser + native), the room protocol, host-to-guest state
  replication with reconnects and a bandwidth budget.
- **Rendering:** many point/spot lights (neon street, day arc), PBR materials, fog/sky, sorted
  transparency (glass), LODs and culling for a city block, maybe baked lighting; 21 shaders to WGSL;
  60 fps in the browser.
- **Characters:** VRM loading (glTF extensions), spring bones (hair, skirts), blendshapes, an
  animation system with crossfades/layers/masks, IK and pose rigs, first-person arms.
- **Content pipeline:** a Unity editor exporter (glTF + Gamic scene JSON) or native world builders.
- **Asset streaming:** on-demand asset packs with async loading (75 MB up front, venues streamed),
  every file under the Worker's 25 MiB limit; see "Threading" (async asset loading).
- **UI and input:** RmlUi with the design tokens (`Tok`) as RCSS, gamepad input (done: `Pad:` bindings,
  `g.input.gamepad()`) and focus navigation (not yet), touch controls; CJK text.
- **Platform:** spatial audio (pan + falloff via `play_samples` so far); speech recognition and
  microphone loudness (done: `speech_*`, `mic_*`; Apple + browser backends, simulated headless).

**Stages:**

1. **Port the sim to C++ (game repo).** The ~30k-line engine-free sim as a pure library, proven by
   running the same replays through the C# and C++ sims and comparing state, plus the engine-free
   tests. Useful on its own (headless bots, balance runs). *Done when* replays match.
   **Done (2026-11-28, `maidwf-gamic`):** every CafeSim method and the client targeting rules are
   ported; 17 MaidWF replays (crew bot runs with and without combat, combat/pet fuzz, evening fuzz
   with 1-4 maids up to day 14) match hash for hash, and FindTarget/Describe match MaidWF's lines.
   Stage 2 has started there: the sim runs inside Gamic as the `maidwf` game.
   **Stage 2 so far:** the cafe is built from the sim's layout; MaidWF's room protocol runs over
   the engine's WebSockets (API v9), and two native processes and two browser tabs play one shift
   through MaidWF's own `room.ts`; VRoid characters come from the .vrm files with MaidWF's clips
   (`tools/vrm_import.py`: J_Bip skeleton, one atlas); the web build runs at the display rate and
   downloads ~6 MB gzipped (wasm 4.0, data 2.0). Left: the cafe UI screens, guests and staff as
   characters, alpha-tested hair/eyes, then the stage 3 comparison with the Unity build.
   **Stage 4 started:** `tools/unity_export.py` reads MaidWF's Unity project without Unity (YAML,
   compressed meshes, materials) and exports the neighborhood, the AkibaStage cafe and its fixture
   art (engine: vertex colors, materials see them, alpha test); the world draws with a port of
   MaidWF's AkibaStage look and camera cutaway; the whole loop plays (chant card, between-days
   screens, boon and evening votes, sounds rendered by MaidWF's own synth, music); a QA autopilot
   plays several days headless. Since then: the web build packs the world in files under the
   Worker's 25 MiB cap (`GAMIC_WEB_SPLIT_ASSETS`, ~46 MiB gzip in all); touch controls (stick,
   prompt buttons) and short-side fit for phones; all twelve tablet pages; the title screen (solo,
   host, join by code); MaidWF's classic outfit on the maid, tinted per player (engine: skinned
   materials and vertex colors, drag scrolling in UI lists, multi-finger scenarios); the evening
   outings on screen (karaoke, watched scenes, physical objectives), the wardrobe and settings; the
   venue interiors (their World prefabs) and the combat levels' greybox (~52 MiB gzip on the web).
   Then the whole cast in MaidWF's outfits and VRM spring bones (engine: 128 joints, `gamic_spring`
   joints swinging after the clip; ~60 MiB gzip on the web). Then facial expressions (engine:
   morph targets on skinned meshes, `MeshRenderer.morph`; ~60 MiB gzip). Then outfit props (engine:
   `Attachment`, a mesh on another entity's joint). It also runs as an iOS app (simulator).
   **Stage 4 done** (2026-11-28, the owner's call). Later, separate tasks for the owner: frame rate
   and touch on a real phone, and the Worker cut-over (MaidWF's deploy).
   **Fidelity pass (2026-11-28, the owner's review):** agent tooling first (save/load state,
   `from_state`, game commands, `step_until`, `observe`, click hit-checks), then MaidWF's third-person
   camera (engine: mouse API), its look (game materials receive shadows, the AkibaStage port, the day
   arc and sky, rendering at the display's pixel density), characters (engine: Animator crossfades and
   clip libraries by joint name; MaidWF's gait, carried items, the animal cast as guests, pedestrians
   and pets), voice (engine: speech recognition on Apple and the web, microphone loudness; chanting,
   greetings, janken and karaoke by voice; the cook beat and ketchup art), and the rest (engine:
   generated audio, `world_to_screen`, gamepads; animalese voices with speech bubbles, guide markers,
   the neighborhood map, the end-of-run screen), then MaidWF's window and glass shaders (AkibaWindow's
   painted panes and interior-mapped venue rooms, MatteGlass, AkibaGlass) and IK (engine: LimbIK and
   joint_position; hands on carried items, feet on stairs). The browser speech and mic bridges were
   exercised with fake recognisers and microphones; real hardware (a microphone, a gamepad) is the
   owner's to try. MaidWF has no localization to port (English UI, Japanese phrases render).
2. **Vertical slice.** The cafe interior, 2 players over the existing Worker, VRM characters with
   basic animation, the cafe UI, on the web build. Builds the networking, character and lighting
   pieces at small scale. *Done when* two browsers play a shift together at 60 fps within the size
   budget.
3. **Decision.** Compare the slice with the Unity build: frame time, download size and load time,
   iteration speed. Continue only if the gains are clear.
4. **Full port** (if continuing): neighborhood and venues via the content pipeline, streaming, every
   UI screen, combat and activities, the QA suite as scenarios and goldens, then cut over the Worker
   (its build-file settings change in the same commit, per MaidWF's constraints).

**Risks:** rendering a lit city block at 60 fps in WebGPU (2); VRM character fidelity, spring bones
and animation feel (2); the volume of prefabs/scenes without a content pipeline (4); network
replication and reconnect parity (2); the size of the codebase relative to the engine (all).

## Soulvade port (2D pixel-art RPG; Mac, then web)

**Goal:** run Soulvade (today Phaser 4 + TypeScript in `../vibe-soulvade`, ~2.1k lines: an
Undertale-style top-down RPG at 384x216, one area so far, Updown Farm) on Gamic in the game repo
`../gamic-soulvade`. The Phaser version stays the reference until the port reaches parity. It is the
first pixel-art game on the engine, so it drives the engine's 2D work. Process: docs/PORTING.md.

**Decisions:**
- **Engine:** pixel-perfect display, crisp pixel-font text, a sprite-sheet animator, screen-space
  sprite-sheet frames (`View::image`), texture sizes, scenario `contains`/`excludes`.
- **Game-side:** dialogue + markup, story queue and flags, soulvading, the battle, box collision against
  area walls (Jolt is overkill for top-down), camera fade/flash/shake, y-sorting (one line: `Sprite.order`
  from the feet), wisps/ash (screen-space so the Spectrum leaves them in colour). The original's tweens
  became timers in state: they animate screen-space drawing, which an engine tween system on component
  fields would not reach, so that system still waits for a game that tweens entities (Robin Rogue).
- **Content:** the art scripts (`tools/art`, Node) moved to the game repo; the area script writes a
  Gamic scene (props, solids, markers) instead of `area.json`.

**Steps:**

1. **Repo + docs.** ✅ `gamic-soulvade` (`gamic/` submodule; `dev-engine` preset builds against
   `../gamic-engine`), assets copied, art tools regenerate them byte for byte.
2. **Pixel display + text (engine).** ✅ `display.json` `"fit": "integer"` (rendered at the virtual
   resolution, shown at the largest whole-number zoom, nearest-filtered; a window opens at a zoom that fits
   the screen) and `"resolution"`; `"pixel_text"` (FreeType monochrome glyphs); scenario `"display"`
   overrides. `testbed_pixel_art` golden + unit tests.
3. **Sprite animator (engine).** ✅ `SpriteAnimator` (cell/origin/stride/columns, frame list, fps, loop;
   sets the Sprite's uv each tick), `sprite_play`, `texture_size` (API 27), shorter JSON fixed arrays.
   `testbed_sprite_animator`.
4. **World (game).** ✅ Area scene, hero and NPCs, collision, camera follow; frames line up with Phaser.
5. **Dialogue, story, Spectrum (game).** ✅ The Spectrum is a game post shader; auras, labels and the
   text box draw after it. Music loops game-side (the music clock plays once).
6. **Battle (game + `View::image`).** ✅ Both endings. Scenarios `soulvade_story_flowers` (Longing
   way, unmasked; determinism) and `soulvade_story_wrath` (Wrath way, killed), generated by
   `tools/make_scenarios.py` from the dialogue data.
7. **Left:** portraits (none exist in the original yet), a hit-flash "fill" tint for screen images
   (a white silhouette texture stands in), a music loop flag, playtest windowed against Phaser, web build.

## Wolfmage port (2D co-op action; web, then Mac)

**Goal:** run Wolfmage (today TypeScript in `../vibe-wolfmage`: a Pixi browser client, an authoritative
Node server, ~25k lines with tests and art tools) on Gamic in a new game repo `../gamic-wolfmage`, with
Robin Rogue's battle VFX in place of its own hit feedback. It is a side-scrolling co-op action game at
640x360: an endless seeded world of biomes, highways, ropes and caves; Dead Cells-style combat authored
as frame data; Monster Hunter-style crafting, quests, towns and a shared world map. The TypeScript
version stays the reference until the port reaches parity. Process: docs/PORTING.md.

**Why it fits:** `packages/shared` is already an engine-free sim (no I/O, all randomness through `Rng` /
`hash2`, fixed 60 Hz ticks, quantised inputs), the same shape as Robin Rogue's `src/sim` and MaidWF's
sim port. Content is JSON (weapons, moves, monsters, recipes, quests, settlements) and the art is drawn
by code (`tools/art/draw`), so neither needs a converter.

**Decisions:**
- **Co-op: a player hosts, through a relay.** The host's game runs the authoritative world in its own
  process, exactly as Wolfmage's server does today (one step per received input, snapshots, tile
  edits, the shared fog of war); guests predict their own movement and reconcile against it, as
  Wolfmage's clients do. Messages go through MaidWF's relay (the Cloudflare Worker room protocol over
  the engine's WebSockets), so nobody forwards a port and a browser tab can host. No dedicated server
  and no engine WebSocket server; a direct connection stays possible on a LAN. When the host leaves
  the session ends (host migration is later); the world save (tile edits + fog) lives with the host.
- **VFX from Robin Rogue.** Copy its `Fx` model (`gamic-robin-rogue/src/game/fx*.cpp`): trauma shake,
  punch zoom, hit-stop and slow-mo, flash / dim / vignette, pre-rendered pixel VFX strips with an
  additive `_light` strip, particle bursts stepping down a hot colour ramp, popups, afterimages and
  delayed effects, all plain data in state (deterministic, scenario-testable), plus the reduce
  flashes / shake settings. It replaces `impactmodel.ts`; Wolfmage's flash atlases, rims and impact
  star stay as inputs. Robin draws its strips at ~3x in a 402-wide view; Wolfmage is 1:1 at 640x360,
  so strips play at whole-number scales and some are redrawn smaller. Solo, hit-stop is real sim
  state as in Robin; in co-op it stays a client-side pose freeze, felt on predicted contact.
- **Copy first, then extract.** Once the VFX work in both games, the general pieces (tracks / tweens,
  trauma camera, strip player, bursts) can move into the engine as one header; not before, so Robin
  Rogue isn't destabilised mid-port.
- **Game-side first:** the tilemap (one mesh per chunk via `g.create_mesh`, materials sampled by world
  position, edge shading), tile collision (swept AABB, one-way platforms; not Jolt, as in Soulvade), the
  code-drawn Monster Hunter HUD. Each moves into the engine only if a second game needs it.
- **Content:** the art tools (Node) move to the game repo and keep writing atlases + manifest; JSON
  content loads into fixed arrays at init.

**Steps:**

1. **Repo + docs.** `gamic-wolfmage` (`gamic/` submodule, `dev-engine` preset against `../gamic-engine`),
   assets copied, art tools regenerate the atlases byte for byte.
2. **Port the sim (game repo).** Worldgen and `tileAt`, collision, movement with ledge grab and
   climbing, combat (frame data, chains, guard / parry, multi-hit, projectiles, AI, spacing shove),
   items, crafting, quests, settlements, exploration, as an engine-free C++ library. Golden data from
   the reference: a TS script dumps tile grids for fixed seeds and chunks, and entity state for
   input-scripted runs; the C++ sim must match (JS math is double: use `double` where it must match, or
   compare within a tolerance). Wolfmage's feel tests ("a full jump clears 4 tiles", "monster wind-ups
   are at least 18 frames") become unit tests or scenarios. *Done when* the dumps match.
3. **Solo in Gamic.** `display.json` integer fit at 640x360 with `pixel_text`; chunk meshes; sprites from
   the drawn atlases through `SpriteAnimator` with Wolfmage's move-to-drawing mapping; tell rims,
   hit-flash atlases and armour overlays; the parallax backdrop; the camera. Scenarios for traversal and
   a fight.
4. **VFX (game).** Robin's `Fx` model driven by sim events (contacts, parries, kills, phase changes),
   tuned to 1:1 pixels; golden screenshots of a hit, a parry and a boss phase.
5. **UI and audio.** The code-drawn HUD (health gauge with damage trail, item bar, quest tracker, boss
   bar); pouch / crafting / quests / dialogue as RmlUi documents with gamepad navigation
   (`g.ui_navigate`); the world map and minimap; the 5x7 bitmap font; the synthesised SFX through
   `g.play_samples`, as Robin did.
6. **Co-op.** The host session (Wolfmage's `session.ts`: input buffer, catch-up steps, interest-managed
   snapshots, tile edits, roster, fog) inside the host's game; guest prediction and reconciliation;
   MaidWF's relay as transport. Port Wolfmage's netcode test (four clients under 10 ticks of jitter,
   zero corrections) as a headless test.
7. **Platforms.** Web build first, then Mac; touch controls (MaidWF's) if it goes mobile.

**Risks:** worldgen matching exactly (terrain is never sent and saves are tile edits, so every client must
generate identical tiles); the netcode's subtle invariants; feel parity of the combat. Rough size: a bit
larger than Robin Rogue's sim, lighter rendering.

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
