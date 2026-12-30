---
id: BUG-2190
title: Rivals loads an old alliance breakup into a different saved campaign
status: fixed
kind: bug
stage: All
reported: 2026-12-29
source: Local campaign review, review/main-c4c41e0d
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4b-world
commits: 819ca185
tests: tests/rivals_tests.cpp tests/rivals_equivalence_tests.cpp
switch: none (campaign-replacement reset invariant for Rivals relations and breakup notices; no runtime disable switch)
signature:
docs:
related: BUG-1579, BUG-1817
---

## Report
Two Rivals campaigns have the same pair of allied players. In A one ally starts a breakup. If the host opens
saved B in that session before the countdown expires, B can inherit the breakup and switch to War even though B
contained an intact alliance.

## Root cause
mods/coop/rivals.cpp:765-792 resets several systems for a different saved world but leaves g_state.rel intact.
At 519-537 matching relations skip set(), preserving A's pending notice, and the existing notice blocks B's
restore. The broadcast copies this notice into B's persistence snapshot at 303-314. The normal tick at 1532-1539
escalates it. The fresh-world path at 745 already resets relations.

## Fix
Updated `mods/coop/rivals.cpp` and `mods/coop/rivals_logic.h` to reset live relationship pairs, proposals,
timers, and breakup notifications at confirmed campaign boundaries before restoring destination records:
- Added `g_state.rel.reset()` on `switched_world` in `disk_load_if_opened()` (`LoadStored`) and
  `apply_handoff_to_open_store()` prior to `apply_persisted_for_present_players()`.
- Added `rel.reset()` in `State::on_stage_enter()` when `force_reset` is true and cleared
  `g_persisted.rel_by_key` / `g_persisted.break_notices_by_key` on `world_changed` in `on_stage_change()`,
  while keeping active alliances and breakup countdowns untouched across same-campaign stage transitions
  (`force_reset == false`).

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan compiling production `mods/coop/rivals.cpp` and `mods/coop/rivals_logic.h` (`tests/rivals_tests.cpp`, `tests/rivals_equivalence_tests.cpp`); live Wine lab (`rivals_history`) queued for integration pass.
switch: none (campaign-replacement reset invariant for Rivals relations and breakup notices; no runtime disable switch)
- Pre-fix FAIL (ASan+UBSan `build/host/asan-ubsan/rivals_tests` `test_bug2190_campaign_switch_relations_and_breakup`):
  10 failed (`1328 passed, 10 failed`): saved intact B inherited A's 50 s breakup notice live, in its persisted
  snapshot, and after save+reparse, then escalated to War at t=161; saved B with its own 25 s P1 breakup
  countdown kept A's 50 s P0 notice instead; Continue handoff B and unsaved different-world switch retained
  A's breakup notice, while empty B and same-campaign A continuation controls passed.
- Post-fix PASS (`819ca185`, ASan+UBSan): `rivals_tests: 1338 passed, 0 failed` and
  `rivals_equivalence_tests: 897 passed, 0 failed`, verifying intact B stays allied past t=161 with zero
  breakup notice or toast, B with its own 25 s P1 countdown expires once at t=136 with no duplicate toast at
  t=161, empty B / Continue handoff B / unsaved world switch clear A's breakup, and continuing A across
  Creature -> Tribe preserves A's original 60 s timer.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `python3 tools/ratchet_lint.py`
  (0 problems), `python3 tools/re_lint.py` (0 problems), `python3 tools/docs_lint.py` (0 problems),
  `python3 tools/labimpact.py --check`, and `python3 tools/dep_cycles.py`.

## History
- 2026-12-29: Opened during the campaign review of main at c4c41e0d.
- 2026-12-30: Fixed in 819ca185 on fix/l4b-world; verified pre-fix FAIL (10 failed) -> post-fix PASS in `tests/rivals_tests.cpp` and `tests/rivals_equivalence_tests.cpp` (ASan+UBSan) and Windows cross-build.
- 2026-12-30: released in 0.8.16.
