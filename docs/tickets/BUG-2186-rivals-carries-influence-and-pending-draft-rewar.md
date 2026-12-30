---
id: BUG-2186
title: Rivals carries Influence and pending draft rewards into an unrelated campaign
status: fixed
kind: bug
stage: All
reported: 2026-12-29
source: Local campaign review, review/main-c4c41e0d
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4b-world
commits: 98c59646
tests: tests/rivals_tests.cpp tests/rivals_equivalence_tests.cpp
switch: none (campaign-replacement reset invariant for Rivals Influence and draft payouts; no runtime disable switch)
signature:
docs:
related: BUG-1551, BUG-1817, BUG-2056
---

## Report
A player who has earned Influence and a pending Rivals winner payout can carry both into an unrelated fresh
campaign opened in the same session. The host can record these balances against the second world and the normal
matching stage can draw the old payout there.

## Root cause
mods/coop/rivals.cpp:727-759 detects a different world and resets its persisted snapshot, but calls
inf.reset_stage and draft.reset_active. Those preserve up to 50 Influence and all pending payouts respectively
(rivals_logic.h:837-847,1276-1297). A broadcast syncs the retained values under the new campaign at
rivals.cpp:269-272,286-290,574. The stored-world path at 765-792 also uses the partial resets and only fills a
pending payout slot if empty at 507-512.

## Fix
Updated `mods/coop/rivals.cpp` and `mods/coop/rivals_logic.h` to retire all world-owned Influence, pending
draft rewards, Chronicle, and catch-up skip state on confirmed campaign replacement before applying the
destination store:
- Replaced `inf.reset_stage()` and `draft.reset_active()` with `inf.reset_all()` and `draft.reset_all()` across
  all confirmed campaign-switch branches in `disk_load_if_opened()` (`ApplyLobbyConfig`, `LoadStored`, and
  `SuppressTogetherSave`) and `apply_handoff_to_open_store()`, plus `g_state.chronicle.reset()` and
  `g_catchup_skipped` reset before `apply_persisted_for_present_players()`.
- Updated `State::on_stage_enter()` in `mods/coop/rivals_logic.h` to call `inf.reset_all()` and
  `draft.reset_all()` when `force_reset` is true (different world/save) and cleared `g_persisted.inf_by_key`
  on `world_changed` in `on_stage_change()`, while preserving `inf.reset_stage()` (50 Influence carryover cap)
  and pending draft payouts across same-campaign stage transitions (`force_reset == false`).

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan compiling production `mods/coop/rivals.cpp` and `mods/coop/rivals_logic.h` (`tests/rivals_tests.cpp`, `tests/rivals_equivalence_tests.cpp`); live Wine lab (`rivals_history`) queued for integration pass.
switch: none (campaign-replacement reset invariant for Rivals Influence and draft payouts; no runtime disable switch)
- Pre-fix FAIL (ASan+UBSan `build/host/asan-ubsan/rivals_tests` `test_bug2186_campaign_switch_influence_and_draft`):
  12 failed (`1293 passed, 12 failed`): empty B retained 50 live/persisted/reparsed Influence and 100 claimable
  Creature payout from A, saved B with its own Influence 25 and 60 Tribe payout kept A's 100 Creature payout
  live and on reparse, clean saved B without host entries retained A's 50/100, Together save suppression and
  unsaved different-world `on_stage_change` retained A's Influence/payout, while same-campaign Creature -> Tribe
  continuity passed.
- Post-fix PASS (`98c59646`, ASan+UBSan): `rivals_tests: 1305 passed, 0 failed` and
  `rivals_equivalence_tests: 897 passed, 0 failed`, verifying empty B, saved B with its own 25 Influence and
  60 Tribe payout (save + reparse + stage-scoped claim), clean saved B, Together save, unsaved different-world
  switch, and same-campaign Creature -> Tribe carryover (50 Influence, 100 Creature payout).
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `python3 tools/ratchet_lint.py`
  (0 problems), `python3 tools/re_lint.py` (0 problems), `python3 tools/docs_lint.py` (0 problems),
  `python3 tools/labimpact.py --check`, and `python3 tools/dep_cycles.py`.

## History
- 2026-12-29: Opened during the campaign review of main at c4c41e0d.
- 2026-12-30: Fixed in 98c59646 on fix/l4b-world; verified pre-fix FAIL (12 failed) -> post-fix PASS in `tests/rivals_tests.cpp` and `tests/rivals_equivalence_tests.cpp` (ASan+UBSan) and Windows cross-build.
- 2026-12-30: released in 0.8.16.
