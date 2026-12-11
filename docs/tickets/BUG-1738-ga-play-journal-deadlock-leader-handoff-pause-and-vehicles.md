---
id: BUG-1738
title: "GA Play Sync & State: GuestJournal act-transition deadlock on leader finish/pause, mid-run leader handoff RestartPlayMode reset, pause-abort stuck clock, duplicate vehicle pairing"
status: fixed
kind: bug
stage: Adventure
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, Late Stages (Civ, Space, Squadron, GA), Wave 1 + Wave 2 Verified)
role: both
versions: 0.8.7.2
fixed_in: 0.8.7.3
branch: main
commits: 3ac8524b, 74d67ba3
tests: make test, adventure_duo, adv_editor
switch:
signature:
docs:
related: BUG-1653, BUG-1670, BUG-1696, BUG-1697
---

## Report
Four verified Galactic Adventures Play run-state, journal, pause, and vehicle-sync bugs:
1. **[HIGH - PERMANENT FOLLOWER DEADLOCK ON ACT TRANSITION WHEN LEADER FINISHES/PAUSES] `mods/coop/adventure_logic.h:674-753`, `mods/coop/adventure.cpp:3119-3158` (`GA-02`):** `GuestJournal::next_action` checks `if (host_state != 3) return {};` at lines `696`, `712`, and `734` before emitting `JumpToAct`. If Leader reaches state `5`/`6` (Win/Loss) or `4` (Pause) on Act 1 while a Follower is still on Act 0, `seq=1 (Act(1))` never consumes and `seq=2 (Outcome)` is never reached, permanently deadlocking the Follower in Act 0.
2. **[HIGH - MID-RUN LEADER HANDOFF FORCES SURVIVING FOLLOWERS TO `RestartPlayMode` TO ACT 0] `mods/coop/adventure_logic.h:379-391`, `mods/coop/adventure.cpp:3143-3156, 3508-3524` (`GA-10`):** When a Guest leader disconnects in Act 1 (`local_act = 1`, `local_completed >= 1`) and Guest 2 is elected leader (`K_WELCOME(new_run_id, act=1, state=3)`), `should_guest_restart_for_new_run` unconditionally hits `if (local_completed > 0) return true;` (`line 388`), forcing Guest 3 to `RestartPlayMode` back to Act 0.
3. **[MEDIUM - LEADER ABORT FROM PAUSE (`4 -> 6`) LEAVES FOLLOWER CLOCK PAUSED] `mods/coop/adventure.cpp:700-715, 1756-1766, 3019-3026` (`GA-15`):** `h_SetState` (`line 1761`) only broadcasts `TIME_PAUSE(0)` on `prev_state == 4 && state == 3`. Aborting from the Pause menu (`4 -> 6`) leaves Follower's `cGameTimeManager` paused (`kGaPauseToken`) on the defeat screen.
4. **[MEDIUM - DUPLICATE VEHICLE PAIRING & UNSET `VehicleBatch::time_ms`] `mods/coop/adventure.cpp:2422-2465` (`GA-16`):** When multiple GA vehicles share `(marker_hash, class_id)`, `follower_apply_vehicles` (`line 2440`) does not exclude local vehicles already bound in `g_paired_vehicles`, binding two `host_key`s to one local vehicle (10 Hz oscillation) while leaving the second vehicle frozen; `batch.time_ms` is also left as `0`.

## Root cause
Overly strict `host_state != 3` / `local_completed > 0` / `state == 3` conditions in journal and state-transition logic, and missing reverse-pairing set for vehicles.

## Fix
- Allow `JumpToAct` when `host_state == 3 || host_state == 5 || host_state == 6` (or fast-forward to `ApplyOutcome` when `Outcome` is queued and `host_state` is `5`/`6`).
- Change `adventure_logic.h:388` to `if (host_act == 0 && local_completed > 0) return true;`.
- Broadcast `TIME_PAUSE(0)` whenever `prev_state == 4 && state != 4`, and call `set_remote_time_pause(false)` on Follower in `ApplyOutcome`.
- Track a reverse `local_serial -> host_key` map in `follower_apply_vehicles` excluding already-paired vehicles, prune dead entries, and set `batch.time_ms = net::now_ms()`.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (adventure_duo (20261210-200837); adv_editor (20261210-201856), 0 faults).
- Unit tests in `tests/adventure_tests.cpp` for `GuestJournal` finish/pause act catch-up and `should_guest_restart_for_new_run` mid-run handoff (`host_act > 0`).
- Live SPORE-lab GA play runs (late-join win catch-up, 3p Guest-leader disconnect handoff, pause-abort).

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
