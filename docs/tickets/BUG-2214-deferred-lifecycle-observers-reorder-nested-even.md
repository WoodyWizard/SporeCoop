---
id: BUG-2214
title: Deferred lifecycle observers reorder nested events ahead of earlier queued transitions
status: fixed
kind: bug
stage: All
reported: 2026-12-29
source: Local lifecycle architecture review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l3-life
commits: 9f193d1e
tests: tests/core_tests.cpp
switch: none (dispatcher FIFO drain contract; verified by native pre-fix FAIL vs post-fix PASS tests)
signature:
docs:
related: BUG-1141, BUG-1533
---

## Report
The lifecycle API promises FIFO handling of reentrant events. An observer posts two joins and the first join
posts a third. Merely deferring the original observer changes the observed order from 1, 2, 3 to 1, 3, 2. This
is a dispatcher contract failure under synthetic subscribers. No specific player-visible ordering failure is
claimed.

## Root cause
mods/coop/lifecycle.h:180-181 documents FIFO. fire at 324-340 drains one growing list. In contrast, pump_game
at 358-374 moves the list aside and calls fire separately for each original item. The first call drains its
descendants before the second original item is dispatched. tests/core_tests.cpp:504-509 and 553 onward check
delayed dispatch and reentrancy separately.

## Fix
Unified pending-event draining in `mods/coop/lifecycle.h` through a single `drain_pending()` helper called
while `fanout().running` is held under `RunGuard` in both `fire()` and `pump_game()`, so nested events posted
while draining deferred observers always enqueue behind previously queued transitions while preserving each
event's attached `game_ok` permission and existing stale-hook purge semantics. Also added `Ctx::join_serial`
(defaulting to 0 in `fire_player()`) and updated `mods/coop/session_glue.cpp` to establish `Remote::join_serial`
before join observers (both `fire_player` and legacy `core.player_events` off paths) and forward the departing
incarnation on leave.

## Verification
- Pre-fix FAIL (`dc8470c5`, same unfixed `pump_game()` as `d7cc4b05`, `tests/core_tests.cpp` under ASan+UBSan):
  immediate controls (`123`, `12345`, immediate leave-then-join and join-then-leave) passed while all 4
  deferred-path assertions failed (`pump_game()` produced `132` instead of `123`, `13425` instead of `12345`,
  and reordered nested slot events ahead of earlier queued transitions in both leave-then-join and
  join-then-leave).
- Post-fix PASS (`9f193d1e`): `tests/core_tests.cpp` (ASan+UBSan and TSan), `tests/npc_tests.cpp` (ASan+UBSan),
  `tests/infra_crypto_equivalence_tests.cpp` (ASan+UBSan), `make -j$(nproc) coop` (zero warnings), and
  `tools/ratchet_lint.py` all pass. Both immediate and deferred paths produce `123` and `12345`, preserve
  per-event `game_ok` flags, pass leave-then-join and join-then-leave for one slot alongside both existing
  stale-hook cancellation tests (`NET-16` and `NET-04`), and deliver `Ctx::join_serial` to sync and deferred
  player hooks.

## History
- 2026-12-29: Opened during architecture review of main at c4c41e0d.
- 2026-12-30: Fixed in 9f193d1e on fix/l3-life; verified with ASan+UBSan, TSan, Windows cross-build, and ratchet_lint.
- 2026-12-30: released in 0.8.16.
