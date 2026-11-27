# vibe

A C++20 game engine built for fast iteration with LLM coding agents, plus two games made with it:
**arena** (3D: Jolt character, physics crates, jump pad, gems) and **orbs** (2D).

- Hot-reloadable C++ gameplay. State and ECS components are reflected and migrate automatically
  when their layout changes.
- JSON scenes and prefabs with actionable validation (`vibe --validate`)
- Deterministic headless scenarios with assertions (including mid-run) and PNG screenshots
- A live debug server (`tools/vibectl.py`) and an MCP bridge (`.mcp.json`), so agents can inspect,
  edit, step and screenshot a running game
- SDL3 GPU renderer: shadows, glTF meshes, GPU-skinned skeletal animation, sprites, debug lines.
  HLSL shaders are compiled by SDL_shadercross to MSL and SPIR-V and hot-reload.
- Immediate-mode in-game UI (`engine/ui.h`) that's scriptable in scenarios
- Jolt Physics, miniaudio, a Dear ImGui inspector, and input recording that turns a play session
  into a test
- Asset pipeline (`tools/asset_pipeline.py`): validation plus an agent-readable `assets/manifest.json`

```bash
cmake --preset dev && cmake --build --preset dev && ctest --preset dev
./build/dev/bin/vibe            # arena;  --game orbs for the 2D game
```

Requires macOS (Metal), CMake ≥ 3.24, Ninja, Python 3. To edit shaders, run `tools/build_shadercross.sh`
once. Without it, the committed compiled shaders are used. Optional: `brew install ccache`.

**Xcode:** `cmake --preset xcode && open build/xcode/vibe.xcodeproj`. Run the `vibe` scheme (it starts
in the repo root with `--game arena`; edit the scheme's arguments for orbs, scenarios or `--serve`).
To hot reload, build the `game_arena` scheme while the game runs. Tests: `ctest --preset xcode`.
Under the debugger, LLDB stops on the crash guard's signals first; press Continue to let it recover.

Docs: [CLAUDE.md](CLAUDE.md) (commands, verification loop, rules) ·
[ARCHITECTURE](docs/ARCHITECTURE.md) · [SCENES](docs/SCENES.md) · [SCENARIOS](docs/SCENARIOS.md) ·
[DEBUG_SERVER](docs/DEBUG_SERVER.md)

Window hotkeys: **F1** inspector · **F2** fly camera · **F3** physics debug · **F5** reload game ·
**F6** reset · **F12** screenshot · **P** pause · **.** step · **Esc** quit.
