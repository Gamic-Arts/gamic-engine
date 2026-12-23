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
- WebGPU renderer (Dawn): shadows, glTF meshes, GPU-skinned skeletal animation, sprites, debug lines.
  WGSL shaders hot-reload; the same renderer targets Metal, Vulkan, D3D12 and the browser.
- Immediate-mode in-game UI (`gamic/ui.h`) that's scriptable in scenarios
- miniaudio, a Dear ImGui inspector, and input recording that turns a play session
  into a test
- Asset pipeline (`tools/asset_pipeline.py`): validation plus an agent-readable `assets/manifest.json`

```bash
cmake --preset dev && cmake --build --preset dev && ctest --preset dev
./build/dev/bin/gamic            # testbed;  --game orbs for the 2D sample
```

Requires macOS on Apple silicon (Metal), CMake ≥ 3.24, Ninja, Python 3. Dawn (WebGPU) is downloaded
as a pinned prebuilt release on first configure. Optional: `brew install ccache`.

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
gamic_add_game_tests(GAMES mygame DETERMINISM some_scenario)   # also lint.* (docs/CONVENTIONS.md)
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

## Optional parts

A game picks which parts of the engine it builds with, one line each before `add_subdirectory(gamic)`
(for example `set(GAMIC_WITH_VOICE ON)`):

| Setting | Default | What it covers |
|---|---|---|
| `GAMIC_WITH_VOICE` | off | speech recognition and microphone loudness (`speech_*`, `mic_*`). On, iOS and macOS apps link the Speech framework and carry the microphone and speech permission texts |
| `GAMIC_WITH_SERVICES` | off | ads, Game Center, iCloud, reminders and `read_app_file`. Needed by `GAMIC_ADMOB_SDK_DIR`, `GAMIC_IOS_GAME_CENTER` and `GAMIC_IOS_ICLOUD_KV` |
| `GAMIC_WITH_RMLUI` | on | screens and menus from `assets/ui` (docs/UI.md). Off, `gamic/ui.h` still works; the back swipe loses its drawn indicator |

Calling into a part that is off fails and logs which setting to turn on, in scenarios too. This repo's own
build has everything on, for the tests.

## Shipping builds

`GAMIC_SHIPPING=ON` turns each `gamic_add_game` into a standalone app: the game is linked into the
executable (no dylib, hot reload, debug server, inspector or tests) and the project's `assets/` plus
the engine's shaders are bundled with it. Same game code, same CMakeLists; the target is still
`game_<name>`. Presets (copy them into a game repo's `CMakePresets.json`):

| Preset | Output | Notes |
|---|---|---|
| `ship-mac` | `build/ship-mac/bin/<game>.app` | Release; still runs `--scenario` for checks |
| `ios-sim` | `build/ios-sim/bin/<game>.app` | Ninja, ad-hoc signed; `xcrun simctl install booted <app>` |
| `ios` | `build/ios/<game>.xcodeproj` | devices: `GAMIC_IOS_TEAM=<team id> cmake --preset ios`, then build/run in Xcode |
| `web` | `build/web/bin/<game>.html` (+ `.js`, `.wasm`, `.data`) | `source ~/emsdk/emsdk_env.sh` first; serve the folder over HTTP (`python3 -m http.server -d build/web/bin`); needs a WebGPU browser |

Per game, before `gamic_add_game`: `set(GAMIC_APP_NAME "My Game")`, `set(GAMIC_BUNDLE_ID com.me.mygame)`,
`set(GAMIC_ORIENTATIONS "UIInterfaceOrientationPortrait")` (iOS; default landscape).
Phones have other aspect ratios than 16:9: `assets/config/display.json` with `{"fit": "short_side"}`
makes the virtual resolution follow the window (short side 720), so games read `g.width`/`g.height`
instead of assuming 1280x720; scenarios test other shapes with `"resolution": [720, 1560]`.
Pixel art: `{"fit": "integer", "resolution": [384, 216], "pixel_text": true}` renders at exactly that
size, shows it at the largest whole-number zoom (nearest-filtered) and draws TrueType text with hard
edges; screenshots are then 384x216. A scenario's `"display"` object overrides these keys.

Docs: [CLAUDE.md](CLAUDE.md) (commands, verification loop, rules) ·
[ARCHITECTURE](docs/ARCHITECTURE.md) · [SCENES](docs/SCENES.md) · [SCENARIOS](docs/SCENARIOS.md) ·
[DEBUG_SERVER](docs/DEBUG_SERVER.md) · [ROADMAP](docs/ROADMAP.md) · [PORTING](docs/PORTING.md)

Window hotkeys: **F1** inspector · **F2** fly camera · **F5** reload game ·
**F6** reset · **F12** screenshot · **P** pause · **.** step · **Esc** quit.
