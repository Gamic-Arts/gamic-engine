# Gamic Engine

A C++20 game engine built for fast iteration with LLM coding agents. Games live in their own repos
and use the engine as a git submodule (see **Making a game** below). This repo holds the engine,
two sample games used by its tests, **testbed** (3D) and **orbs** (2D), and the agent tooling.

- Hot-reloadable C++ gameplay. State and ECS components are reflected and migrate automatically
  when their layout changes.
- JSON scenes and prefabs with actionable validation (`gamic --validate`)
- Deterministic headless scenarios with assertions (including mid-run) and PNG screenshots
- A live debug server (`tools/gamicctl.py`) and an MCP bridge (`.mcp.json`), so agents can inspect,
  edit, step and screenshot a running game
- SDL3 GPU renderer: shadows, glTF meshes, GPU-skinned skeletal animation, sprites, debug lines.
  HLSL shaders are compiled by SDL_shadercross to MSL and SPIR-V and hot-reload.
- Immediate-mode in-game UI (`gamic/ui.h`) that's scriptable in scenarios
- Jolt Physics, miniaudio, a Dear ImGui inspector, and input recording that turns a play session
  into a test
- Asset pipeline (`tools/asset_pipeline.py`): validation plus an agent-readable `assets/manifest.json`

```bash
cmake --preset dev && cmake --build --preset dev && ctest --preset dev
./build/dev/bin/gamic            # testbed;  --game orbs for the 2D sample
```

Requires macOS (Metal), CMake ≥ 3.24, Ninja, Python 3. To edit shaders, run `tools/build_shadercross.sh`
once. Without it, the committed compiled shaders are used. Optional: `brew install ccache`.

**Xcode:** `cmake --preset xcode && open build/xcode/gamic.xcodeproj`. Run the `gamic` scheme (it starts
in the repo root with `--game testbed`; edit the scheme's arguments for orbs, scenarios or `--serve`).
To hot reload, build the `game_testbed` scheme while the game runs. Tests: `ctest --preset xcode`.
Under the debugger, LLDB stops on the crash guard's signals first; press Continue to let it recover.

## Making a game

A game repo adds this repo as a submodule and owns its `assets/`:

```bash
git submodule add <gamic repo url> gamic
```

```cmake
cmake_minimum_required(VERSION 3.24)
project(mygame LANGUAGES C CXX)
set(GAMIC_DEFAULT_GAME mygame CACHE STRING "")   # assets default to ${CMAKE_SOURCE_DIR}/assets
add_subdirectory(gamic)
gamic_add_game(mygame src/mygame.cpp)            # -> build/<preset>/bin/libgame_mygame.dylib
enable_testing()
gamic_add_game_tests(GAMES mygame DETERMINISM some_scenario)
```

Game code is one reflected struct whose methods are the callbacks:

```cpp
#include <gamic/gamic.h>
using namespace gamic;

struct MyGame {
    int score = 0;
    void init(Game& g) { g.load_start_scene("scenes/mygame.json"); }
    void update(Game& g) { if (g.input.pressed("jump")) score++; }
    void render(View& v) const { v.text({12, 12}, format("score %d", score)); }
};
GAMIC_STATE(MyGame, score)
GAMIC_GAME(MyGame, "mygame")
```

Run tools from the game repo root (`gamic/tools/gamicctl.py`, `gamic/tools/asset_pipeline.py`);
they treat the current directory as the project. The `arena` repo is the reference example.

Docs: [CLAUDE.md](CLAUDE.md) (commands, verification loop, rules) ·
[ARCHITECTURE](docs/ARCHITECTURE.md) · [SCENES](docs/SCENES.md) · [SCENARIOS](docs/SCENARIOS.md) ·
[DEBUG_SERVER](docs/DEBUG_SERVER.md) · [ROADMAP](docs/ROADMAP.md)

Window hotkeys: **F1** inspector · **F2** fly camera · **F3** physics debug · **F5** reload game ·
**F6** reset · **F12** screenshot · **P** pause · **.** step · **Esc** quit.
