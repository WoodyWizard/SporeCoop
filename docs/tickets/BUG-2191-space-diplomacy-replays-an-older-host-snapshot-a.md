---
id: BUG-2191
title: Space diplomacy replays an older host snapshot after newer war and peace updates in the same receive pass
status: fixed
kind: bug
stage: Space
reported: 2026-12-29
source: Local module review, December 29
role: guest
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l5b-replay
commits: 0f991037
tests: tests/space_tests.cpp (Space diplomacy causal snapshot vs delta replay ordering (BUG-2191))
signature:
docs:
related: BUG-0544, BUG-1733
---

## Report
In Space Together, the host sends a periodic table for an already contacted, neutral NPC, then
declares war on it. When the guest receives both messages before the next outside-frame callback,
it declares war and immediately makes peace. Starting from war and sending a newer peace update
instead puts the guest back at war. The next authoritative table may repair the flags, but the
guest has already made two opposing diplomatic calls.

## Root cause
* `mods/coop/space_diplomacy.cpp:1558-1619` queues `K_STATE` in `g_in` and accumulates `K_SNAP`
  in a separate `g_snap_in` table. Completing a table sets a flag. Lines 1477-1483 schedule
  just one callback. Multiple valid messages can arrive before it runs
  (`mods/coop/net/session.cpp:1574-1582`, `sporekit/console.cpp:63-71`).
* `inbox_task` (1424-1448) applies all ordinary changes before the complete table regardless of
  receipt order. `reconcile` (1309-1332) calls the opposite state function when the older flags
  differ. The recent-local-action guard does not apply to a guest observing two host messages.
  Periodic snapshots are sent at lines 1931-1933.

## Fix
Added `diplo::CausalInbox` and `diplo::recent_local_action_guards_reconcile` in `mods/coop/space_diplomacy.h` and updated `mods/coop/space_diplomacy.cpp` so partially assembled `K_SNAP` chunks remain isolated in `partial_snap` outside the replay stream, while each completed snapshot (`last != 0`) is enqueued into the same FIFO causal `stream` as `K_EVENT`, `K_STATE`, `K_CONTACT`, `K_TRIBUTE`, and `K_ASK` messages with its own `recs`, `reply_to`, and `epoch`. Preserved the 8-second recent-local-action guard per snapshot `reply_to`, `kKeepMax` (512) and `kMaxSnapIn` (512) caps, `diplomacy.keep_away` retention, and partial-chunk cleanup on malformed chunks or epoch mismatch without disturbing already-completed snapshots.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan against unmodified production `mods/coop/space_diplomacy.cpp` plus `build/host/asan-ubsan/space_tests`; live Wine lab (`space_diplomacy`, `space_diplo_away`) queued for integration pass.
switch: none (preserving causal receipt ordering between completed host snapshots and diplomacy deltas is an unconditional correctness fix with no legacy toggle needed)
- Pre-fix FAIL (ASan+UBSan native repro against unmodified `mods/coop/space_diplomacy.cpp`): `snap+state(batch) initial_war=0` emitted `calls=WP` leaving `final_war=0` (`FAIL snap+state(batch) initial_war=0: expected final_war=1 got 0`), and `snap+state(batch) initial_war=1` emitted `calls=PW` leaving `final_war=1` (`FAIL snap+state(batch) initial_war=1: expected final_war=0 got 1`).
- Post-fix PASS (`0f991037`, `build/host/asan-ubsan/space_tests`): verified snapshot-then-war (`calls=W, final_war=1`), war-then-correcting-snapshot (`calls=WP, final_war=0`), snapshot-then-peace (`calls=P, final_war=0`), peace-then-correcting-snapshot (`calls=PW, final_war=1`), `W_RESET_RECONTACT` peace reset in both orders, separate-drain control, multi-chunk snapshot assembly surviving intermediate drains and malformed chunks without touching completed snapshots, per-snapshot `reply_to` local-action guard isolation, `kMaxSnapIn=512` / `kKeepMax=512` limits, and per-item world epoch pruning.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `python3 tools/ratchet_lint.py`, `python3 tools/re_lint.py`, `python3 tools/docs_lint.py`, `python3 tools/labimpact.py --check`, `python3 tools/msg_manifest.py check`, `python3 tools/refactor_oracle.py --verify`, and `python3 tools/dep_cycles.py --forbid space_map.cpp:spacecoop.cpp --forbid creations.cpp:species_line.cpp`.

## History
- 2026-12-29: Opened after reproducing both reversed transitions against main c4c41e0d.
- 2026-12-30: Fixed on `fix/l5b-replay` (`0f991037`) and verified with ASan+UBSan `space_tests` and Windows cross-build.
- 2026-12-30: released in 0.8.16.
