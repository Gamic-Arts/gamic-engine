# Gamic Engine

A C++20 game engine that AI coding agents can play, test and fix games on. An agent (or you) can drive a running
game from the command line, look at screenshots, check the result, and replay the whole thing exactly.

![A scripted session: commands read the screen, steer the player to the orbs and check the score](docs/images/session.gif)

> **Status: 0.1, early.** The API will change between versions, so games pin a commit. Development needs a Mac with
> Apple silicon; games ship to macOS, iOS, Android and the browser.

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

Needs macOS on Apple silicon, Xcode's command line tools, and `brew install cmake ninja python`. The first configure
downloads the pinned dependencies (Dawn as a prebuilt release). Optional: `brew install llvm` for the code style
tests (skipped without it) and `brew install ccache` for faster rebuilds.

This repo holds the engine and two sample games its tests use: **testbed** (3D, exercises every feature) and
**orbs** (2D). Games live in their own repos and use the engine as a git submodule.

**Xcode:** `cmake --preset xcode && open build/xcode/gamic.xcodeproj`. Run the `gamic` scheme (it starts
in the repo root with `--game testbed`; edit the scheme's arguments for orbs, scenarios or `--serve`).
To hot reload, build the `game_testbed` scheme while the game runs. Tests: `ctest --preset xcode`.
Under the debugger, LLDB stops on the crash guard's signals first; press Continue to let it recover.

## Making a game

```bash
mkdir mygame && cd mygame && git init
git submodule add https://github.com/Gamic-Arts/gamic-engine.git gamic
python3 gamic/tools/new_game.py mygame

cmake --preset dev && cmake --build --preset dev
./build/dev/bin/gamic            # move the square with WASD or the arrow keys
ctest --preset dev               # its scenario, scene and asset checks
```

`new_game.py` writes a small working game: the build files, `src/mygame.cpp`, an input map, a scene, a scenario (a
test that plays the game) and a `CLAUDE.md` that points agents at the engine's docs. While the game runs, change
`src/mygame.cpp` and rebuild: the running game picks it up and keeps its state.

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

Run tools from the game's folder (`gamic/tools/gamicctl.py`, `gamic/tools/asset_pipeline.py`): they treat the current
directory as the project.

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
`game_<name>`. Presets (`new_game.py` copies them into the game):

| Preset | Output | Notes |
|---|---|---|
| `ship-mac` | `build/ship-mac/bin/<game>.app` | Release; still runs `--scenario` for checks |
| `ios-sim` | `build/ios-sim/bin/<game>.app` | Ninja, ad-hoc signed; `xcrun simctl install booted <app>` |
| `ios` | `build/ios/<game>.xcodeproj` | devices: `GAMIC_IOS_TEAM=<team id> cmake --preset ios`, then build/run in Xcode |
| `android` | `build/android/bin/<game>.apk` | arm64; set `ANDROID_NDK_HOME` (and `ANDROID_HOME` if the SDK isn't next to the NDK); JDK 17 |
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

## Licence

[MIT](LICENSE). The libraries it uses keep their own licences: see
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md), which also says what a shipped game has to include.
