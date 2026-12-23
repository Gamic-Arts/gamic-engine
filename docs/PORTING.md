# Porting a game to Gamic

How to move an existing game (Phaser, three.js, SpriteKit, Unity, ...) onto Gamic. Ports are how the
engine grows: each one finds the engine's gaps, and filling them well is half the work. The live
plans for each port are in [ROADMAP.md](ROADMAP.md).

## The rules

1. **Upgrade the engine where the port needs it.** Don't work around a missing engine feature in game
   code if the feature is general. Add it to the engine, properly, and use it from the game.
2. **Pull a feature into the engine when it benefits the engine long-term.** Ask:
   - Would a second game plausibly use it as is? (pixel-perfect scaling, sprite-sheet animation,
     tweens, looping music: yes. A dialogue markup or a battle system: no.)
   - Is it free of this game's content and rules?
   - Does it fit the engine's model: reflected components and state, deterministic `update`,
     scriptable from scenarios, visible in dumps?
   All three yes: engine. Otherwise it stays in the game repo, written so it could move later; it
   moves once a second game needs it.
3. **The original stays the reference until the port reaches parity.** Don't delete or stop
   maintaining it. Prove each ported piece against it: golden data (seeded logic output, replays),
   screenshots at fixed points, the same story/level flow.
4. **Every engine feature lands like any engine change:** a testbed scenario that exercises it (with
   a golden screenshot if it's visual), `GAMIC_ENGINE_API_VERSION` bumped if `game_api.h` changed,
   `CLAUDE.md` / the relevant `docs/*.md` updated, `ctest --preset dev` green (testbed and orbs keep
   working). Commit it in this repo first; the game repo then moves its `gamic/` submodule to it.
5. **No game-specific code in the engine,** and no engine code linked into the game (go through
   `GamicEngineAPI`).

## Setting up the game repo

- A sibling folder named `<game>-gamic` or `gamic-<game>`, with this repo as the `gamic/` submodule,
  `CMakeLists.txt` (`gamic_add_game`, `gamic_add_game_tests`), a copy of this repo's
  `CMakePresets.json`, and its own `assets/`, `tests/golden/`, `CLAUDE.md` and `README.md`.
  `gamic-soulvade`, `maidwf-gamic` and `live-wire` are working examples.
- While engine work is in flight, build the game against your engine checkout instead of the
  submodule: `set(GAMIC_ENGINE_DIR ${CMAKE_SOURCE_DIR}/gamic CACHE PATH ...)` + `add_subdirectory(${GAMIC_ENGINE_DIR}
  gamic)` in the game's CMakeLists and a `dev-engine` preset with `"GAMIC_ENGINE_DIR": "${sourceDir}/../gamic-engine"`
  (`gamic-soulvade` does this). Once the engine change is committed and pushed, move the submodule to it.
- Copy the original's assets as they are. Keep its content tools (art generators, exporters) and
  point their output at `assets/`; where a tool writes the old engine's level format, have it write
  Gamic scene JSON instead, so `--validate` and the inspector work on it.

## Doing the port

1. **Read the whole original first** and list every engine feature it uses (rendering, text, audio,
   input, physics, animation, tweens, cameras, effects, platform services). Mark each as: Gamic has
   it / engine gap / game-side.
2. **Write the plan as a section in ROADMAP.md:** goal, decisions, numbered steps with a *Done when*
   each, risks. Keep it current as steps land (✅ Done: what landed, with scenario names).
3. **Engine gaps first** when they block the next game step, each with its testbed scenario.
4. **Port in playable slices** (e.g. walk around, then talk, then fight), each with scenarios that
   drive it headless and assert on state. Add game QA verbs (`g.commands()`: jump to a story beat,
   set a flag, start a fight) so scenarios and agents can reach any state quickly.
5. **Determinism:** the original's timers, tweens and random calls become state (`Rng` in state,
   timers in ticks). Wall-clock and unseeded randomness have no place in `update`.
6. **Parity check:** screenshots of the same moments from both versions, side by side; the same
   flows end in the same state. Then note what's left in the roadmap section.

## Common translations

| Original | Gamic |
| --- | --- |
| Scenes / screens (Phaser `Scene`, Unity scenes) | one state struct with a mode field; scene JSON per area; RmlUi documents for menus |
| Game objects with behaviour | entities + reflected components; behaviour in `update` |
| `setTimeout`, `delayedCall`, coroutines | tick counters / timers in state |
| Tweens, delayed calls | timers in state (seconds; -1 = not running) and a function of them in render |
| Bitmap/TTF text | `View::text(font, ...)`; RmlUi for laid-out screens |
| Sprite sheets, animations | `Sprite` + `SpriteAnimator` (`sprite_play`); in screen space, `View::image` with a uv rect |
| Arcade physics (top-down AABB) | game-side box collision (the engine has no physics) |
| Camera follow / shake / fade | camera entity transform; full-screen rects in `render` |
| Pixel art (`pixelArt`, integer zoom, bitmap fonts) | `display.json` `{"fit": "integer", "resolution": [w, h], "pixel_text": true}` |
| Pixel-art icons in menus (SwiftUI `Image` with `.interpolation(.none)`) | RCSS `@spritesheet` + `decorator: image(cell)`, `display.json` `"pixel_ui": true` |
| Colour filters on the world, UI in colour | a game post shader (`PostProcess.material`); draw what stays in colour in `render` |
| Scene stack (a dialogue scene over the world) | one update that runs the overlay first; ignore world input on the tick the overlay closes |
| localStorage / UserDefaults | `g.save/load(name, pod)` |
