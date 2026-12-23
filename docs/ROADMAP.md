# Roadmap

Planned engine work, in rough priority order. A feature lands once a game needs it, together with a testbed
scenario that exercises it.

## Windows and Linux

Dawn already covers Vulkan and D3D12. What's left is pinning those packages in `cmake/Dependencies.cmake` and
porting the platform code: hot reload (`dlopen`), the crash guard (signals), the debug server's sockets and the
window surface. Development needs an Apple silicon Mac until then.

## Android platform services

Ads, game services, the cloud store and reminders have Apple backends only; on Android they report unavailable
(`engine/src/platform/services_android.cpp`).

## Transform hierarchy

**Today:** `Transform` is always in world space. There is no parent/child relationship, so attached
objects (a weapon in a hand, a turret on a vehicle, UI anchored to an entity) have to be moved by
game code every tick.

**Likely shape:**
- A `Parent` component (`GAMIC_F_ENTITY parent`) and a local-space `Transform`; the engine computes
  a world matrix per tick in parent-before-child order (keep iteration deterministic).
- Scene/prefab JSON: `"parent": "<entity name>"` (forward references already work for entity fields);
  prefab instances spawn as a subtree.
- Destroying a parent destroys (or detaches) its children — decide and document.
- Attachment to skeleton joints (`Animator`) as a follow-up: parent = entity + joint index.

**Open questions:**
- Interpolation: interpolate local transforms, then compose, so children don't jitter.
- Dumps/inspector: show local values, plus a computed world position for scenario `expect`.

**Done when:** a testbed scenario attaches a child to a moving parent and asserts the child's world
position at specific frames; `determinism.*` still passes.

## Threading beyond the single-threaded simulation

**Today:** everything runs on one thread — `update`, render submission, asset loading.
That is the price of the byte-identical determinism tests, and it is fine at current scale.

**Options, cheapest first:**
1. **Async asset loading.** Decode PNG/glTF/WAV on worker threads; handles stay valid and resolve
   to a placeholder until ready. Headless scenarios should wait for loads so results stay
   deterministic.
2. **Render thread.** After each tick, copy what rendering needs (interpolated transforms, mesh,
   sprite, UI and debug-draw lists) into a frame snapshot that a render thread consumes. The
   simulation never waits on the GPU.
3. **Parallel game systems.** Only if a game needs it; it would require an API for jobs with
   declared component reads/writes. Deterministic ordering is the hard part.

**Constraints to keep:** fixed 60 Hz tick, ordered iteration, `render` never mutates simulation
state, crash guard still covers every game call, hot reload never races a worker thread.

**Done when:** each step lands with `ctest --preset dev` green, including `determinism.*`, and a
measured speedup in a stress scene (add one to testbed if needed).
