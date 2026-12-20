---
id: BUG-1980
title: World: a pending host load can outlive Leave or a newer campaign request
status: fixed
kind: bug
stage: All
reported: 2026-12-19
source: BUG-0427 follow-up on world::drop_share_loads and outside-frame callbacks
role: guest
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: f68c2c84
tests: tests/core_tests.cpp (world_load_dispatch)
signature:
docs:
related: BUG-0427, BUG-0074, BUG-1744, BUG-1968
---

## Report
If a guest leaves after a received campaign has cleared the menu queue but before
the game runs its load callback, the old host's world can still open. A newer
campaign request can also be overtaken by an older callback.

## Root cause
Observed in `world.cpp`. The callback owns the load parameters after BUG-1744.
The menu queue is cleared before dispatch. `drop_share_loads` only knew about
the menu, editor and transfer queues. It could neither cancel the callback nor
invalidate the pending reconnect receipt for that share.

## Fix
Track the dispatched load until its matching callback consumes it once. Session
end cancels a host share and preserves a local request. An accepted newer load
supersedes older dispatched or deferred work. Include the pending callback in
`load_queued`. `coop.fix world.load_dispatch off` restores the old queue behavior.

## Verification
no-fail-run: the interval between dispatch and the native message pump is tested
deterministically in `tests/core_tests.cpp`. No claim of a naturally timed in-game race.

- PASS with `clang++ -std=c++20 -Imods/coop tests/core_tests.cpp` and the resulting binary.
  The same suite passed with AddressSanitizer, LeakSanitizer and UndefinedBehaviorSanitizer.
- FAIL for each independent mutation of `LoadDispatch` in a temporary header copy.
  Ignoring Leave, accepting the wrong generation and dropping local requests each
  failed two assertions. Keeping work after supersession failed one.
- The changed `world.cpp` compiled cleanly to the Windows DLL and passed live integration
  in `out/lab/20261219-182653` (`world_queue` 121 s, `adventure_save` 117 s, 0 faults).

## History
- 2026-12-19: opened.
- 2026-12-19: implemented callback ownership, verified queue transitions/mutations, and passed live `world_queue` and `adventure_save` (`out/lab/20261219-182653`).
- 2026-12-19: released in 0.8.9.
