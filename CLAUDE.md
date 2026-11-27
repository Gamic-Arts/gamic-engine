# vibe — LLM-friendly C++ game engine + game

C++20 engine (SDL3 + SDL GPU/Metal) with a hot-reloadable game dylib. Everything is designed so an
agent can change code, run it headless, and verify the result (state dump + assertions + screenshots)
without a human looking at the screen.

## Commands (run from repo root)

```bash
cmake --preset dev                      # configure (first time / after CMakeLists changes)
cmake --build --preset dev              # build engine + game + tests
ctest --preset dev                      # unit tests + every scenario + determinism check
./build/dev/bin/vibe                    # windowed, with hot reload
./build/dev/bin/vibe --scenario assets/scenarios/smoke.json   # headless run, prints JSON summary
cmake --build --preset dev --target game                       # rebuild only the game (hot reload)
```

Other presets: `release`, `asan` (ASan+UBSan; crash guard disabled).

## The verification loop — do this after every change

1. Build: `cmake --build --preset dev`. Fix all warnings in our code (`-Wall -Wextra -Wconversion …`).
2. Run the relevant scenario headless. The last stdout line is a JSON summary:
   `{"result":"pass","ticks":240,"failures":[],"renderer":"gpu","screenshots":[...],...}`
   Exit codes: 0 pass, 1 expectation failed, 2 setup/usage error, 3 game crashed.
3. For visual changes, **open the screenshot PNGs** the scenario wrote (under `out/`) and look at them.
4. For gameplay changes, add or extend a scenario in `assets/scenarios/` with `expect` assertions
   that prove the behavior. Every scenario file is automatically a ctest.
5. Run `ctest --preset dev` before declaring done.

Useful one-offs: `vibe --headless --frames 120 --screenshot 120:out/x.png --dump-state out/x.json`.
`--log-json` gives machine-readable logs. `--no-gpu` runs simulation only.

## Layout

```
engine/include/engine/game_api.h   C ABI between engine and game (the ONLY contract)
engine/include/engine/game.h       header-only C++ helpers for game code (Vec2, Rng, action_id, logf)
engine/src/app/        main loop: windowed + headless runs, engine API wiring, overlay
engine/src/host/       game dylib loading, hot reload, crash guard
engine/src/render/     SDL GPU 2D batched renderer, MSL shaders, screenshots
engine/src/input/      action map (assets/config/input.json) + per-tick edge detection
engine/src/scenario/   scenario JSON parsing + expectation evaluation
engine/src/core/       logging, args, fixed timestep
game/src/game.cpp      the game (hot reloaded)
assets/                config/, scenarios/, textures/  (all text or PNG — no binary formats)
tests/                 doctest unit tests + determinism check
docs/                  ARCHITECTURE.md, SCENARIOS.md
tools/                 helper scripts (placeholder art generator)
```

## Hot reload rules (game code)

The engine owns the game's state memory and keeps it byte-for-byte across reloads.

- `GameState` must stay **trivially copyable** (there's a `static_assert`). No `std::string`,
  `std::vector`, virtuals, or pointers into the dylib (string literals, function pointers) — they
  dangle after reload. Use fixed arrays and engine handles (`VibeTexture`) instead.
- **Changing `GameState`'s layout? Bump `kStateVersion`.** The engine then re-runs `init` instead of
  reinterpreting old bytes. (Size changes are detected automatically, reorderings are not.)
- No mutable globals/statics in the game — they reset on reload. Put it in `GameState`.
- `update` must be deterministic: only use `frame->dt`, input via the API, and `vibe::Rng` stored in
  state. Never wall-clock time or `rand()`.
- `render` must not mutate simulation state (it gets `const void*`).
- `dump_state` should expose everything a scenario might want to assert on.
- Changing `game_api.h` structs/signatures → bump `VIBE_ENGINE_API_VERSION` and rebuild everything.

## Conventions

- C++20, 4-space indent, `.clang-format` in repo. Engine code in `namespace vibe`.
- Keep files focused (< ~500 lines); one module per folder under `engine/src/`.
- Errors must be actionable: say what failed, the path/value involved, and how to fix it.
- Log via `VIBE_INFO/WARN/ERROR("category", fmt, ...)` in engine code; `vibe::logf(api, ...)` in game code.
- Input is action-based: add actions to `assets/config/input.json`, query with
  `api->action_down(vibe::action_id("name"))`. Never read raw keys in game code.
- Third-party deps are pinned in `cmake/Dependencies.cmake` only.
- Shaders are MSL (macOS only) in `engine/src/render/shaders_metal.h` for now.

## Don't

- Don't add engine features the game doesn't need yet.
- Don't link engine code into the game target — go through `VibeEngineAPI`.
- Don't commit `build/` or `out/`.
