# Scenarios

A scenario is a JSON file that runs the game headless and deterministically: scripted input, PNG
screenshots, a JSON state dump, and assertions on that dump. Every file in `assets/scenarios/` is
registered as a ctest (`scenario.<name>`).

```bash
./build/dev/bin/vibe --scenario assets/scenarios/smoke.json
```

## Format

```json
{
  "description": "what this proves",
  "frames": 240,
  "seed": 42,
  "input": [
    { "frame": 0,  "action": "move_right", "down": true },
    { "frame": 60, "action": "move_right", "down": false }
  ],
  "screenshots": [ { "frame": 240, "path": "out/smoke/end.png" } ],
  "dump_state": "out/smoke/state.json",
  "expect": [
    { "path": "/player/x", "op": ">", "value": 7.5 },
    { "path": "/orbs/0", "op": "exists" }
  ]
}
```

| Field | Meaning |
|---|---|
| `frames` | Ticks to simulate (60 ticks = 1 second). Default 60. |
| `seed` | Passed to the game's `init`. Default 1. |
| `input` | Action state changes. `down` defaults to `true`. Actions must exist in `config/input.json`. |
| `screenshots` | PNGs of the frame at that point. Paths are relative to the working directory. |
| `dump_state` | Where to write the game's `dump_state` JSON (optional). |
| `expect` | Assertions. `path` is a JSON pointer into the dump. Ops: `== != < <= > >= exists`. |

**Timing:** "frame N" = the moment N ticks have completed. Input at frame N affects tick N.
A screenshot at frame 0 shows the state right after `init`; at frame `frames`, the final state.

CLI flags override/extend a scenario: `--frames`, `--seed`, `--dump-state`, `--screenshot N:path`.

## Output

Logs go to stderr. The last stdout line is a JSON summary:

```json
{"result":"pass","ticks":240,"seed":42,"renderer":"gpu","expectations":4,"failures":[],
 "screenshots":["out/smoke/start.png","out/smoke/end.png"],"dump_state":"out/smoke/state.json"}
```

`renderer` is `"null"` when no GPU was available. Screenshots are then skipped with a warning, but
the simulation and assertions still run.

Exit codes: `0` pass, `1` expectation failed, `2` setup error, `3` game crashed.
