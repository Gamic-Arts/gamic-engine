# Debug server, gamicctl and MCP

Every windowed run (and `gamic --serve`) listens on `127.0.0.1:7777` (`--port N`, `--port 0` off).
The protocol is one JSON object per line in each direction.

It accepts connections from this computer only. A line that isn't a JSON object ends the connection, so a web page
can't slip commands in through a browser request, and `screenshot` / `save_state` only write inside the folder the
engine was started in. Other programs you run can still connect: turn it off with `--port 0` if that matters.
Shipped apps don't have it.

```bash
./build/dev/bin/gamic --serve --game testbed          # headless + paused; or just run the game windowed
tools/gamicctl.py status
tools/gamicctl.py input move_up down && tools/gamicctl.py step 60 && tools/gamicctl.py input move_up up
tools/gamicctl.py get player
tools/gamicctl.py set player Transform '{"position": [0, 6, 0]}'
tools/gamicctl.py screenshot out/now.png
tools/gamicctl.py raw '{"cmd": "load_scene", "path": "scenes/testbed_menu.json"}'
tools/gamicctl.py help
```

| cmd | args | result |
|---|---|---|
| status | | game, tick, paused, entities, faulted, audio {device, plays, voices} |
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
| inspector | `visible`, `select` | windowed only |
| load_scene / reset / reload / quit | | |

Errors come back as `{"ok": false, "error": "..."}` with the valid options listed.

## MCP

`.mcp.json` registers `tools/gamic_mcp.py` (stdlib only). Claude Code asks you to approve it on
first use. Its tools:

- `gamic_run_scenario {scenario, extra_args?}`: runs headless and returns the summary plus every
  screenshot as an image
- `gamic_serve {game?, scene?, port?}`: starts `gamic --serve`, or reuses a running engine
- `gamic_command {command}`: any command from the table above
- `gamic_screenshot {path?}`: returns the current frame as an image

## Agents: jump, observe, act

- `{"cmd":"save_state","path":"out/states/s.json"}` / `{"cmd":"load_state",...}`: the whole game (entities,
  state, blobs, tick) to a file and back; `"blobs": false` leaves out all blobs and `"blobs": ["a", "b"]` keeps only those (decoded audio is big and init remakes it). Scenarios start
  from one with `"from_state"`, the command line with `--load-state`.
- `{"cmd":"step_until","path":"/state/phase","op":"==","value":"shop"}`: run until a dump condition holds.
- `{"cmd":"observe"}`: what the player sees: entities in view (screen px, distance, components) nearest
  first, and the visible UI elements (id, text, rect), topmost document first.
- `{"cmd":"game","text":"..."}`: a game command; games read `g.commands()` (and should answer `help`).
- `{"cmd":"speech","alternatives":["..."],"final":true}` (or `"text"`): a speech result, as if the microphone heard it
  (games read `g.speech_results()`; headless/`--serve` runs simulate the microphone).
- `{"cmd":"mic","level":0.8}`: the simulated microphone's loudness (`g.mic_level()`).

## Recording

`gamic --record out/rec/my_session.json` writes your play session as a scenario on exit (seed,
frames, input transitions, an end screenshot, and a `/tick` expectation). Replay it with
`--scenario`, add `expect` entries, and move it into `assets/scenarios/` to make it a regression test.
