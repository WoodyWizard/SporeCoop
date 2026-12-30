---
id: BUG-2211
title: Reloading a decided Civ Rivals majority restores a full catch-up timer
status: fixed
kind: bug
stage: Civ
reported: 2026-12-29
source: Local campaign review, review/main-c4c41e0d
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l6-race
commits: 342e09d9
tests: tests/rivals_tests.cpp (test_bug2211_civ_majority_reload_catchup), tests/rivals_equivalence_tests.cpp (test_shared_persistence_and_handoff)
signature:
docs:
related: BUG-2021, BUG-2097
---

## Report
A Civ Rivals player reaches the required majority and starts the shortened 20-second wrap-up. Saving and
reopening the campaign with both players present and only the winner ranked can restart the full default
300-second catch-up. This can delay the Space transition unless trailing players skip.

## Root cause
mods/coop/rivals.cpp:2005-2015 caps the initial Civ majority timer. The saved record contains the rank at
284-285. Restore uses the configured duration at 558-564 and rivals_logic.h:2191-2195 starts it without the
original cap. civ_rivals.cpp:4907-4933 updates progress but skips reporting an existing rank, and
rivals.cpp:1998-2000 also short-circuits a ranked player. Active catch-up blocks advance at
civ_rivals.cpp:5162-5167.

## Fix
Persisted effective remaining catch-up time and race completion state in `mods/coop/rivals_logic.h` and `mods/coop/rivals.cpp`, and reapplied the Civ majority wrap-up cap on legacy saves once city totals arrive:

- Added optional backward-compatible `PersistedWorld::SavedCatchup` (`cu <stage> <flags> <rem_tenths>`) to `PersistedWorld::encode()` / `decode()`, populated in `sync_persisted_from_state()` and guest `export_handoff_blob()`, and preserved while ranked finishers are offline.
- Extended `reconcile_persisted_race_state()` with `persisted_stage_finished` and wired `apply_persisted_for_present_players()` to restore the effective remaining catch-up duration (or `stage_finished` when already completed) without reopening catch-up, awarding duplicate Chronicle points, or triggering a second draft.
- Added `civ_player_has_majority()` and `cap_civ_majority_catchup()` in `mods/coop/rivals_logic.h` and invoked `cap_civ_majority_catchup()` from `apply_persisted_for_present_players()`, `set_player_progress()`, and idempotent `report_stage_complete()` so legacy saves without a `cu` line cap back to 20 s once city totals become known without resetting shorter timers or duplicating rewards.
- Initialized `g_state.race` stage on fresh store reload and preserved persisted stage race state across `kLoad` -> first stage entry in `on_stage_change()`.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan compiling production `mods/coop/rivals.cpp` and `mods/coop/rivals_logic.h` (`tests/rivals_tests.cpp::test_bug2211_civ_majority_reload_catchup`, `tests/rivals_equivalence_tests.cpp`); live Wine lab (`rivals_civ`) deferred to integration pass.
switch: rivals.core (existing master Rivals switch governs race persistence and catch-up wrap-up; no separate reload-cap switch needed)
- Pre-fix FAIL (`build/host/asan-ubsan/rivals_tests` `test_bug2211_civ_majority_reload_catchup`): 18 failed (`1580 passed, 18 failed`): reloading 19 s into the 20 s Civ majority wrap-up failed to restore the 1 s remainder and reopened 300 s catch-up, finished-stage reload reopened catch-up, legacy saves ignored city totals in `set_player_progress()` and idempotent `report_stage_complete()`, and absent-winner rejoin reopened 300 s instead of 1 s.
- Post-fix PASS (`342e09d9`, ASan+UBSan): `rivals_tests: 1602 passed, 0 failed` (final gate `1697 passed, 0 failed`), `rivals_equivalence_tests: 910 passed, 0 failed`, `wire_golden_tests`, `wire_tests`, and `validate_tests` all pass, verifying 19 s -> ~1 s resume, finished reload without second draft/points, legacy save 20 s cap on both `set_player_progress()` and `report_stage_complete()`, no-majority Civ (stays 300 s) and Tribe (200 s remainder) controls, and solo/absent-winner reloads.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `msg_manifest.py check` + `--self-test`, `refactor_oracle.py --verify`, `ratchet_lint.py`, `re_lint.py`, `docs_lint.py`, `labimpact.py --check`, and `dep_cycles.py` (`net_out_edges=0`).

## History
- 2026-12-29: Opened during the campaign review of main at c4c41e0d.
- 2026-12-30: Fixed in `342e09d9` on `fix/l6-race`; verified pre-fix FAIL (18 failed) -> post-fix PASS in `tests/rivals_tests.cpp` and `tests/rivals_equivalence_tests.cpp` (ASan+UBSan) and Windows cross-build.
- 2026-12-30: released in 0.8.16.
