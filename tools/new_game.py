#!/usr/bin/env python3
"""Creates a new game project that uses this engine: a small game that builds, runs and passes its tests.

  mkdir mygame && cd mygame && git init
  git submodule add <this repo's url> gamic
  python3 gamic/tools/new_game.py mygame

  tools/new_game.py NAME              write the project into the current directory
  tools/new_game.py NAME --into DIR   write it somewhere else

NAME is what `gamic --game NAME` runs: lowercase letters, digits and underscores, starting with a letter. The
engine is expected in the project's gamic/ folder. Files that already exist are never overwritten: the command
stops before writing anything.
"""
import argparse
import json
import os
import re
import shutil
import subprocess
import sys

ENGINE_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

CMAKE = """cmake_minimum_required(VERSION 3.24)
project(@name@ LANGUAGES C CXX)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON) # for the lint tests

set(GAMIC_DEFAULT_GAME @name@ CACHE STRING "Game run when --game is not given")
if(NOT EXISTS ${CMAKE_SOURCE_DIR}/gamic/CMakeLists.txt)
    message(FATAL_ERROR "gamic/ is empty: run `git submodule update --init`")
endif()
# Optional engine parts go here, e.g. set(GAMIC_WITH_VOICE ON); see gamic/README.md "Optional parts".
add_subdirectory(gamic)

set(GAMIC_APP_NAME "@Name@")
gamic_add_game(@name@ src/@name@.cpp)

enable_testing()
gamic_add_game_tests(GAMES @name@ DETERMINISM @name@_smoke)
"""

GAME = """// @Name@: move the square with WASD, the arrow keys or a gamepad. Scene: assets/scenes/@name@.json.
#include <gamic/gamic.h>

using namespace gamic;

// Moves with the "move" actions (assets/config/input.json).
struct Mover
{
    float speed = 6.0f; // units per second
};
GAMIC_COMPONENT(Mover, speed)

struct @Name@Game
{
    int moves = 0; // how many times the player has started moving

    void init(Game& g) { g.load_start_scene("scenes/@name@.json"); }

    void update(Game& g)
    {
        const Vec2 move = g.input.axis("move");
        g.each<Mover, Transform>([&](Entity, Mover& mover, Transform& transform)
        {
            transform.position.x += move.x * mover.speed * g.dt;
            transform.position.y += move.y * mover.speed * g.dt;
        });
        for (const char* action : {"move_left", "move_right", "move_up", "move_down"})
        {
            if (g.input.pressed(action))
            {
                ++moves;
            }
        }
    }

    void render(View& v) const
    {
        v.clear(rgba(0.07f, 0.08f, 0.12f));
        v.text({16, 16}, format("moves %d", moves), 2.0f);
    }
};
GAMIC_STATE(@Name@Game, moves)

GAMIC_GAME(@Name@Game, "@name@", Mover)
"""

INPUT = {"actions": {
    "move_left": ["A", "Left", "Pad:Left", "Pad:LeftStickLeft"],
    "move_right": ["D", "Right", "Pad:Right", "Pad:LeftStickRight"],
    "move_up": ["W", "Up", "Pad:Up", "Pad:LeftStickUp"],
    "move_down": ["S", "Down", "Pad:Down", "Pad:LeftStickDown"],
}}

SCENE = {"game": "@name@", "entities": [
    {"name": "camera", "components": {"Transform": {"position": [0, 0, 10]}, "Camera": {"ortho_height": 12}}},
    {"name": "player", "components": {
        "Transform": {}, "Sprite": {"size": [1, 1], "color": [0.35, 0.75, 1.0, 1.0]}, "Mover": {}}},
]}

SCENARIO = {
    "description": "Holds right for a second: the player moves 6 units.",
    "game": "@name@",
    "frames": 60,
    "input": [{"frame": 0, "action": "move_right", "down": True}],
    "screenshots": [{"frame": 60, "path": "out/@name@_smoke/end.png"}],
    "expect": [
        {"path": "/state/moves", "op": "==", "value": 1},
        {"path": "/entities/player/Transform/position/0", "op": ">", "value": 5.5},
    ],
}

MCP = {"mcpServers": {"gamic": {"command": "python3", "args": ["gamic/tools/gamic_mcp.py"]}}}

GITIGNORE = "build/\nout/\n.cache/\n.DS_Store\n"

CLAUDE = """# @Name@

A game on the Gamic engine, which is the git submodule in `gamic/`. **Read `gamic/CLAUDE.md` first**: how to write
game code, the verification loop and the rules. Run its tools from this folder, e.g. `gamic/tools/gamicctl.py status`.

```bash
cmake --preset dev && cmake --build --preset dev     # build
./build/dev/bin/gamic                                # play
ctest --preset dev                                   # scenarios, validation, lint
python3 gamic/tools/asset_pipeline.py manifest       # after adding or changing assets
python3 gamic/tools/lint.py --root . --paths src --fix   # format the code
```

- `src/@name@.cpp`: the game. `assets/`: scenes, input, scenarios (each scenario is a test).
- Don't edit `gamic/` for this game; engine changes go in the engine's own repo.
"""


def fill(template, name):
    """The template with the game's name filled in: @name@ as given, @Name@ in CamelCase."""
    camel = "".join(part.capitalize() for part in name.split("_"))
    text = template if isinstance(template, str) else json.dumps(template, indent=2) + "\n"
    return text.replace("@name@", name).replace("@Name@", camel)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("name")
    parser.add_argument("--into", default=".", help="project folder (default: the current directory)")
    args = parser.parse_args()
    if not re.fullmatch(r"[a-z][a-z0-9]*(_[a-z0-9]+)*", args.name):
        sys.exit(f"new_game: \"{args.name}\" can't be a game name: use lowercase letters, digits and underscores, "
                 "starting with a letter (e.g. space_race)")
    if args.name in ("gamic", "engine", "test"):
        sys.exit(f"new_game: \"{args.name}\" is taken by the build; pick another name")
    root = os.path.abspath(args.into)
    if root == ENGINE_ROOT:
        sys.exit("new_game: this is the engine's own folder. Make a folder for the game, add the engine to it as "
                 "gamic/, and run gamic/tools/new_game.py from there (see README \"Making a game\")")

    files = {path.replace("@name@", args.name): fill(template, args.name) for path, template in {
        "CMakeLists.txt": CMAKE,
        "src/@name@.cpp": GAME,
        "assets/config/input.json": INPUT,
        "assets/scenes/@name@.json": SCENE,
        "assets/scenarios/@name@_smoke.json": SCENARIO,
        ".mcp.json": MCP,
        ".gitignore": GITIGNORE,
        "CLAUDE.md": CLAUDE,
    }.items()}
    taken = [path for path in [*files, "CMakePresets.json"] if os.path.exists(os.path.join(root, path))]
    if taken:
        sys.exit(f"new_game: already in {root}: {', '.join(taken)}. Nothing was written; move them away first")

    for path, text in files.items():
        full = os.path.join(root, path)
        os.makedirs(os.path.dirname(full), exist_ok=True)
        with open(full, "w", encoding="utf-8") as file:
            file.write(text)
    shutil.copy(os.path.join(ENGINE_ROOT, "CMakePresets.json"), root)
    subprocess.run([sys.executable, os.path.join(ENGINE_ROOT, "tools", "asset_pipeline.py"), "manifest"],
                   cwd=root, env={**os.environ, "GAMIC_PROJECT_ROOT": root}, check=True, stdout=subprocess.DEVNULL)

    print(f"Created {args.name} in {root}. Next:\n"
          "  cmake --preset dev && cmake --build --preset dev\n"
          "  ./build/dev/bin/gamic          # play it\n"
          "  ctest --preset dev             # its tests")


if __name__ == "__main__":
    main()
