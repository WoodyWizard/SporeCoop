---
id: BUG-2158
title: Adventure leader handoff drops confirmed Collect credit while the new leader is paused
status: fixed
kind: desync
stage: Adventure
reported: 2026-12-29
source: Local gameplay review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4b-run
commits: 4b670d35
tests: tests/adventure_tests.cpp
signature:
docs:
related: BUG-1789, BUG-2100
---

## Report
During a two-item Collect objective, have a captain open Esc. Let another captain collect the first item, then
transfer leadership to the paused player after the commit has arrived but before resuming. The new leader can
count the second pickup as only the first, risking a blocked goal with limited items.

## Root cause
GuestJournal::enqueue in adventure_logic.h:1870-1893 preserves an independent confirmed count only for Bring. In
state 4, guest_journal_tick in adventure.cpp:5451-5456 leaves Collect pending. On promotion, apply_leader_info
(6143-6169) extracts Bring holds, then reset_guest_run_state (1375-1386) clears the journal and native queue.
host_start_fresh_run (1902-1922) only finds the older native count. The old leader has already accepted the
item. Its count is no longer available to the new journal.

## Fix
Added `ConfirmedGoal`, `GuestJournal::confirmed_collect` (recorded in `GuestJournal::enqueue` for Collect
commits and uncredits, cleared on `reset()`), `GuestJournal::take_handoff_collect(mission, continuing)`,
`merge_queued_collect_jobs()`, and `HostJournal::adopt_collect()` in `mods/coop/adventure_logic.h`. On same-mission
live/paused promotion in `apply_leader_info()` (`mods/coop/adventure.cpp`), extract both journal-confirmed Collect
state and any deferred native Collect jobs from `g_adv_jobs` before `reset_guest_run_state()`, reconcile the
latest absolute count into `g_host_journal.goal_counts` for the current act, and queue a single
`AdvJobKind::RestoreGoal` job when local native progress lags behind so resume (`4 -> 3`) restores once without
duplicating the second pickup. Genuine restarts, mismatched missions, and mismatched acts remain isolated.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan (`tests/adventure_tests.cpp`) and an isolated production `adventure.cpp` handoff probe compiling `apply_leader_info`, `host_start_fresh_run`, and `dispatch_run_message`; live Wine lab (`adventure_duo`, `adventure_shared`) queued for integration pass.
switch: none (handoff state preservation invariant for confirmed and queued Collect progress)
- Pre-fix FAIL (production `mods/coop/adventure.cpp` handoff probe under ASan+UBSan): paused Collect handoff reported `kind=7 pause=1 handoff=1 native=0 leader=0 seq=0 late=0 restore_jobs=0 second_obj=0 after_second=1` (dropped confirmed 1/2 and counted second pickup as 1/2), while non-paused Collect (`after_second=2`) and paused Bring (`restore_jobs=1 after_second=2`) controls passed.
- Post-fix PASS (`4b670d35`, ASan+UBSan `build/host/asan-ubsan/adventure_tests` `test_bug2158_paused_collect_handoff` and production `adventure.cpp` handoff probe): paused Collect handoff reports `kind=7 pause=1 handoff=1 native=0 leader=1 restore_jobs=1 after_second=2`; deferred queued `AdvNativeJob` Collect commits reconcile cleanly; resume restores native `0 -> 1` once before advancing to `2/2` with no duplicate; non-paused Collect queues 0 redundant restore jobs; genuine restart, wrong mission, and wrong act stay isolated (`adventure_tests: ALL OK`).
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `wire_tests`, `wire_golden_tests`, `validate_tests`, `npc_tests`, `msg_manifest.py check/--self-test`, `ratchet_lint.py`, `re_lint.py`, `docs_lint.py`, `labimpact.py --check`, and `dep_cycles.py` (`net_out_edges=0`).

## History
- 2026-12-29: Opened from the local review of c4c41e0d. No live game test yet.
- 2026-12-30: Fixed in 4b670d35 on fix/l4b-run; verified with ASan+UBSan unit tests, production adventure.cpp probe, Windows cross-build, and repo lints.
- 2026-12-30: released in 0.8.16.
