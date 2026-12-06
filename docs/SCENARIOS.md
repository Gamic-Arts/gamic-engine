# Scenarios

A scenario is a JSON file that runs the game headless and deterministically: scripted input, PNG
screenshots, a JSON state dump, and assertions on that dump. Every file in `assets/scenarios/` is
registered as a ctest (`scenario.<name>`).

```bash
./build/dev/bin/gamic --scenario assets/scenarios/testbed_character.json
```

## Format

```json
{
  "description": "what this proves",
  "game": "testbed",
  "scene": "scenes/testbed.json",
  "frames": 240,
  "seed": 42,
  "input": [
    { "frame": 0,  "action": "move_right", "down": true },
    { "frame": 60, "action": "move_right", "down": false }
  ],
  "screenshots": [ { "frame": 240, "path": "out/example/end.png" } ],
  "dump_state": "out/example/state.json",
  "expect": [
    { "path": "/state/score", "op": ">=", "value": 1 },
    { "path": "/entities/player/Transform/position/1", "op": ">", "value": 1.8, "frame": 35 },
    { "path": "/entities/player/CharacterController/on_ground", "op": "==", "value": true }
  ]
}
```

| Field | Meaning |
|---|---|
| `game` | Which game dylib to load (`libgame_<name>.dylib`, e.g. `testbed`). CLI `--game` overrides. |
| `scene` | Scene override passed to the game's `init` (small focused test scenes). |
| `frames` | Ticks to simulate (60 ticks = 1 second). Default 60. |
| `resolution` | Virtual resolution `[width, height]` for this run (default 1280x720), e.g. `[720, 1560]` for a portrait phone. |
| `display` | Overrides keys of `config/display.json` for this run, e.g. `{"fit": "integer", "pixel_text": true}`. |
| `safe_area` | Safe-area insets `[left, top, right, bottom]` in virtual px (what a notch / home indicator covers), e.g. `[0, 62, 0, 34]`. |
| `seed` | Passed to the game's `init`. Default 1. |
| `realtime` | `true` paces ticks to the wall clock (60 ticks take one second) instead of running as fast as possible: for tests that talk to the network (`ws_*`), whose replies take real time. Such runs are not deterministic. |
| `clock` | The calendar clock at the start (`g.local_time()`: daily challenges, streaks), `"2026-11-30T23:59:00"` or `"2026-11-30"`; it advances with simulated time. Default `2026-01-01T12:00:00`. Windowed runs use the real local time. |
| `locale` | The device language the game sees (`g.language()`), e.g. `"de"`, `"pt-BR"`. Default `"en"`; windowed runs use the device's. |
| `services` | How the simulated platform services behave (game_api.h; `platform/services.h`): `ads` (consent given, default true), `tracking_prompt` (iOS: ads wait for `ads_request_tracking`, default false), `fill` (ads load), `reward` (a rewarded ad is watched through), `signed_in` (game services), `notify` (`"granted"` / `"denied"`), `cloud` (the cloud store's values at start: key -> string) and `app_files` (files an earlier version left: name -> contents). Dumps show `/services`: the states, `ads_shown`, `scores` (best per board), `achievements`, `shown` (screens opened), `cloud` (key -> size) and `notifications` (id -> "yyyymmdd hhmm title: body"). |
| `input` | Action state changes. `down` defaults to `true`. Actions must exist in `config/input.json`. Pointer events: `{"frame": N, "pointer": [x, y], "down": true}` (virtual pixels, for UI); `"move": true` drags without changing the button. `"finger": N` (N ≥ 1) makes it touch finger N instead of the mouse, so several fingers can be down at once (a stick and a button). Instead of `frame`, `"time": 1.2345` places the event at an exact sub-tick time (games read it via `input_events`). `"deliver_frame": N` delivers it late, emulating a frame hitch: the event keeps its `time`. `{"frame": N, "click": "#id"}` clicks a UI document element (docs/UI.md); it fails if something on top would catch a real click there. `{"frame": N, "mouse": [dx, dy], "wheel": w, "right": true}` moves the mouse / turns the wheel / holds the right button (`"middle": true` the middle one; `g.input.mouse()`). A mouse pointer press (no `finger`) is the left button: it also holds actions bound to `"Mouse:Left"`, as `"right"` does `"Mouse:Right"`. `{"frame": N, "command": "text"}` sends a game command (`g.commands()`), the game's own QA verbs ("day 3", "give yen 500"). `{"frame": N, "speech": ["best", "alt"], "final": true}` delivers a speech result as if the microphone heard it (headless runs simulate the microphone; `"final": false` for an interim result). `{"frame": N, "mic_level": 0.8}` sets the simulated microphone loudness (`g.mic_level()`). `{"frame": N, "pad_left": [x, y]}` / `"pad_right"` holds a gamepad stick (`g.input.gamepad()`). |
| `screenshots` | PNGs of the frame at that point. Paths are relative to the working directory. Optional `"golden": "tests/golden/x.png"` (relative to the project root, the folder holding `assets/`) makes it a visual regression test: the run fails if the image differs by more than `max_mean_diff` (mean per-channel difference, 0-255, default 1.5) or `max_changed_frac` (share of pixels with a channel off by > 24, default 0.01). A `<name>.diff.png` marks changed pixels red. `--update-goldens` writes the goldens; a missing golden fails the run. |
| `dump_state` | Where to write the full state dump JSON (optional). |
| `from_state` | Start from a save state (path relative to the project root, like goldens) instead of the scene (debug server `save_state`; `--load-state` on the command line): skip to day 3 of a run, an open menu, a boss fight. |
| `expect` | Assertions. `path` is a JSON pointer into the dump. Ops: `== != < <= > >= exists`, and `contains` / `excludes` (a substring of a string, or an element of an array). Optional `frame` evaluates mid-run. |

The dump (also from `{"cmd":"dump"}`) is `{"tick", "game", "state": {...game state...},
"entities": {"<name or name#index>": {"id", "name", "<Component>": {...}}}}`, so paths look like
`/state/score` and `/entities/crate_5/RigidBody/linear_velocity/1`. Open a `dump_state` file to see
every available path. When the game uses music or blobs, the dump also has `/music/{playing,time,duration}`
and `/blobs/<name>` (size in bytes).

**Timing:** "frame N" = the moment N ticks have completed. Input at frame N affects tick N.
A screenshot at frame 0 shows the state right after `init`; at frame `frames`, the final state.

CLI flags override/extend a scenario: `--frames`, `--seed`, `--dump-state`, `--screenshot N:path`.

## Output

Logs go to stderr. The last stdout line is a JSON summary:

```json
{"result":"pass","game":"testbed","ticks":240,"seed":42,"renderer":"gpu","expectations":4,"failures":[],
 "screenshots":["out/example/end.png"],"dump_state":"out/example/state.json","sounds_played":2}
```

`renderer` is `"null"` when no GPU was available. Screenshots are then skipped with a warning, but
the simulation and assertions still run.

Exit codes: `0` pass, `1` expectation failed, `2` setup error, `3` game crashed.
