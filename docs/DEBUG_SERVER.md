# Debug server, vibectl and MCP

Every windowed run (and `vibe --serve`) listens on `127.0.0.1:7777` (`--port N`, `--port 0` off).
The protocol is one JSON object per line in each direction.

```bash
./build/dev/bin/vibe --serve --game arena          # headless + paused; or just run the game windowed
tools/vibectl.py status
tools/vibectl.py input move_up down && tools/vibectl.py step 60 && tools/vibectl.py input move_up up
tools/vibectl.py get player
tools/vibectl.py set player Transform '{"position": [0, 6, 0]}'
tools/vibectl.py screenshot out/now.png
tools/vibectl.py raw '{"cmd": "raycast", "origin": [0, 10, 0], "direction": [0, -1, 0]}'
tools/vibectl.py help
```

| cmd | args | result |
|---|---|---|
| status | | game, tick, paused, entities, bodies, faulted, audio {device, plays, voices} |
| pause / resume / step | `n` | `step` runs n ticks immediately (works while paused) |
| dump | | `{tick, game, state, entities}`, the same shape scenario `expect` paths use |
| entities | `component?` | keys, ids, component names |
| get / destroy | `entity` | entity = name, dump key (`crate#7`) or id |
| set | `entity`, `component` + `values` or `components` | partial update, validated |
| state / set_state | `values` | game state struct |
| spawn | `prefab?`, `name?`, `components?` | new entity |
| input | `action`, `down` | held until released (ORed with keyboard) |
| screenshot | `path`, `window?` | PNG of the next game frame; `window: true` captures what the window shows (incl. inspector) |
| pointer | `x`, `y`, `down?` | move/press the UI pointer (virtual pixels) |
| raycast | `origin`, `direction`, `max_distance` | hit entity/point/normal/distance |
| physics_debug | `enabled` | collider wireframes (visible in screenshots) |
| inspector | `visible`, `select` | windowed only |
| load_scene / reset / reload / quit | | |

Errors come back as `{"ok": false, "error": "..."}` with the valid options listed.

## MCP

`.mcp.json` registers `tools/vibe_mcp.py` (stdlib only). Claude Code asks you to approve it on
first use. Its tools:

- `vibe_run_scenario {scenario, extra_args?}`: runs headless and returns the summary plus every
  screenshot as an image
- `vibe_serve {game?, scene?, port?}`: starts `vibe --serve`, or reuses a running engine
- `vibe_command {command}`: any command from the table above
- `vibe_screenshot {path?}`: returns the current frame as an image

## Recording

`vibe --record out/rec/my_session.json` writes your play session as a scenario on exit (seed,
frames, input transitions, an end screenshot, and a `/tick` expectation). Replay it with
`--scenario`, add `expect` entries, and move it into `assets/scenarios/` to make it a regression test.
