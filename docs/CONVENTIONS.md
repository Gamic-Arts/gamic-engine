# Code conventions

These apply to the engine and to every game built on it. The goal is code a person can read top to bottom
without decoding it. Most of the rules are checked by tools; the rest are checked in review.

| Check | Tool | Run it |
|---|---|---|
| Formatting (braces, spacing, line length) | clang-format, `.clang-format` | `tools/lint.py format` (`--fix` rewrites) |
| Names, one declaration per line, nested `?:`, function size | clang-tidy, `.clang-tidy` | `tools/lint.py tidy` |
| File length (800 lines) | `tools/lint.py` | `tools/lint.py length` |

`ctest --preset dev` runs all three as `lint.format`, `lint.tidy` and `lint.length`, and a game repo gets the
same tests from `gamic_add_game_tests` with the engine's rules. They need LLVM: `brew install llvm`.

## Formatting

Braces go on their own lines, for functions, types, control statements and lambdas:

```cpp
void Physics::step(float dt)
{
    if (paused_)
    {
        return;
    }
    g.each<Walker>([&](Entity entity, Walker& walker)
    {
        walker.speed = 0;
    });
}
```

- Every `if`, `else`, `for` and `while` has braces, even around one line. clang-format adds them.
- The one exception: a short function defined inside a class body may stay on one line, such as a getter:
  `float width() const { return width_; }`. A short lambda passed as an argument may too:
  `std::erase_if(items, [](const Item& item) { return item.dead; });`.
- 4-space indent, 110 columns. Run `tools/lint.py --fix` (or your editor's clang-format) rather than
  formatting by hand.
- Code in another language inside C++ (browser JavaScript in `EM_JS` / `EM_ASM`) goes between
  `// clang-format off` and `// clang-format on`: the formatter would treat it as C++ and break it
  (`!==` becomes `!= =`).

## Names

Names say what a thing is, in plain words, and are as short as that allows: `entity`, `body`, `track`,
`document`, `seconds`, `hit_count`. Not `e`, `rb`, `t`, `n`; not `the_rigid_body_component_for_this_entity`.

- **Short names are allowed only where they are the clearest name:**
  - loop counters `i`, `j`, and `it` for an iterator;
  - coordinates and math: `x`, `y`, `z`, `w`, `u`/`v` and `uv` for texture coordinates, `a`/`b` for the two
    operands of `min`, `lerp`, `dot` (`a`/`b`/`c` for the corners of a triangle), and `t` for an interpolation
    fraction;
  - `dx`, `dy`, `dz` for a change in x, y, z;
  - `dt` (tick length), `id`, `ui`, `ok`, `fd` (a file descriptor), `io` (ImGui's IO), `ad` (an advert), `up` (a direction, beside `right` and `forward`), `ik` (inverse kinematics);
  - `g` and `v`: the `Game&` and `View&` a game's callbacks receive (every game uses them, everywhere).

  Use them only in those meanings: an `Rml::Element*` is `element`, not `x`; a `Track&` is `track`, not `t`.
- **Common abbreviations are fine** when they are the word people say: `pos`, `dir`, `vel`, `min`/`max`,
  `src`/`dst`, `rgba`, `fps`, `hp`, `ms`. Spell out anything a newcomer would have to guess (`cc` →
  `controller`, `rb` → `body`, `ec` → `error`).
- **Units go in the name or the comment** when they are not obvious: `delay_seconds`, `radius_px`,
  `kSpringRate = 11.0f; // rad/s`.
- **Booleans read as yes/no questions:** `visible`, `is_document`, `has_transitions`, `leaving`.

Case (checked):

| What | Style | Example |
|---|---|---|
| Types, type aliases, template parameters | `PascalCase` | `PhysicsWorld`, `Track` |
| Functions, methods, variables, parameters, members, namespaces | `snake_case` | `apply_impulse`, `body_count` |
| Private and protected members | `snake_case_` | `tracks_` |
| Constants (`constexpr`, `static const`), `enum class` values | `kPascalCase` | `kMaxBounce` |
| Macros | `UPPER_CASE` | `GAMIC_COMPONENT` |
| C API (`game_api.h`) | `Gamic` prefix on types, `GAMIC_` on enum values and macros | `GamicEntity` |

Reflected fields (components and game state) are also data names: scenes, prefabs and scenarios refer to
them in JSON. Renaming one is a data change; update the JSON and the scenarios with it.

## Comments

- **Every API function has a comment** saying what it does, in a full sentence above the declaration. "API"
  means everything a game can call (`game_api.h`, `gamic.h`, `game.h`, `ui.h`, `math.h`, `meshes.h`) and
  every public method of an engine module's header. Say:
  - what it does, and what it returns (including what it returns when it fails);
  - units and ranges of its parameters, when they are not obvious from the type and name;
  - when it may be called, if that is restricted ("only in `update`", "after `init`").

  ```cpp
  // Plays a sound file once. path: relative to assets/ ("sounds/jump.wav"). volume: 0..1.
  // A file that can't be loaded plays nothing; the log says why. Headless runs count it without sound.
  void play_sound(const char* path, float volume = 1.0f) const;
  ```

  A getter whose name already says everything (`float width() const`) needs no comment. In the C function
  table (`GamicEngineAPI`), one comment may describe a group of entries that work together (the `ws_*` or
  `music_*` calls); the C++ layer over it (`gamic.h` and the headers it includes) comments each function.
- **Every file starts with a comment** saying what the module is for and, for a header, how to use it.
- **Comments in function bodies explain why**, not what: the reason for an order, a constant, a workaround,
  a platform quirk. If a comment only restates the next line, delete it; if a block needs a "what" comment,
  it probably wants to be a function with that name.
- Write comments as sentences a newcomer can follow. Avoid clipped shorthand ("its run: dur + delay (s)").

## Structure

- **One declaration per line** (checked): not `float a = 0, b = 1;`.
- **No nested `?:`** (checked). A single `?:` for a simple choice is fine; anything more is an `if` or a small
  function.
- **Functions stay short:** aim for under 50 lines. The check fails at 80 lines or 5 levels of nesting. Split
  by step, and name each step.
- **Files stay focused:** aim for under 500 lines; the check fails above 800. Split by responsibility
  (`app.cpp`, `app_render.cpp`, `app_debug.cpp`, ...).
- **Named constants instead of bare numbers** for tuning values and thresholds, with their unit:
  `constexpr float kSlopPoints = 10.0f;`. Obvious values (0, 1, 0.5 for half, array sizes from the type) can
  stay inline.
- **No duplicated logic.** Two copies of the same few lines become a helper with a name that says what it
  does.

## Everything else

The project rules in `CLAUDE.md` still apply: C++20, engine code in `namespace gamic`, actionable error
messages, deterministic `update`, no mutable globals in game code, trivially copyable state and components.

## Tools for a pass

- `tools/lint.py --fix` formats, then lists what is left (names, function size, file length).
- `tools/rename.py renames.json` renames local variables and parameters exactly, the way the compiler sees
  them (libclang), and refuses a new name that would clash. Members, types and functions: rename by hand or
  with your editor's rename.
- A function over the limit splits by step. When the steps need much of a class's private state (the debug
  commands, a scenario run), a `friend struct` in the `.cpp` keeps the header short (`DebugCommands`,
  `ScenarioRun` in `engine/src/app`).

When a tool and this document disagree, fix the one that is wrong in the same change.
