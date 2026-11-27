# Architecture

## Process model

```
vibe (executable)                         libgame.dylib (hot reloaded)
├─ App: loop, windowed/headless           └─ vibe_get_game_exports() -> VibeGameExports
├─ Renderer (SDL GPU → offscreen RT)          init / on_reload / update / render / dump_state
├─ ActionMap + ActionState (input)
├─ GameModule (dlopen copy, reload, crash guard)
└─ game memory block (engine-owned)  ◄── game state lives here, survives reloads
```

The only contract is `engine/include/engine/game_api.h`: plain C structs and function pointers,
versioned with `VIBE_ENGINE_API_VERSION`. The game links nothing from the engine.

## Frame flow

- **Fixed timestep** at 60 Hz (`core/timestep.h`). `update` is called only in whole ticks;
  `render` gets an `alpha` for interpolation. Windowed mode caps backlog at 5 ticks per frame.
- **Input** is sampled once per tick into actions. Key presses between ticks are latched so short
  taps aren't lost. Headless runs set the same actions from the scenario script.
- **Rendering** always targets a fixed-size offscreen texture (virtual resolution, default 1280×720).
  Windowed mode blits it letterboxed to the swapchain; screenshots read it back, so headless and
  windowed pixels match.

## Hot reload

1. `GameModule::poll_reload` checks the dylib mtime every 200 ms and waits until it's 300 ms old.
2. The dylib is copied to `$TMPDIR/vibe-hot-reload/game_<pid>_<gen>.dylib` and `dlopen`ed. Unique
   names avoid dyld caching and file-lock problems.
3. If `state_version` or `state_size` changed, state is zeroed and `init` runs. Otherwise
   `on_reload` runs and the old state is used as-is.
4. Game calls run under a signal-based crash guard (SIGSEGV/BUS/FPE/ILL/TRAP/ABRT). A crash pauses
   the game and shows an overlay. The next successful reload clears it.

## Roadmap hooks

- **Phase 2:** component reflection → ECS (engine-owned), JSON scenes, generic state dump, debug
  command interface (socket/MCP), input record/replay.
- **3D:** depth buffer + 3D pipeline next to the 2D one, `cgltf` meshes, a perspective camera, and
  **Jolt Physics** behind a thin `PhysicsWorld` interface (added to `cmake/Dependencies.cmake`).
- **Cross-platform shaders:** author in HLSL and compile to MSL/SPIR-V/DXIL with SDL_shadercross at
  build time.
