---
id: BUG-2181
title: A guest Cell card from a previous planet blocks reporting or picking it in a new campaign
status: fixed
kind: bug
stage: Cell, Creature
reported: 2026-12-29
source: Local campaign review, review/main-c4c41e0d
role: guest
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4b-world
commits: 4993142a
tests: tests/history_rivals_tests.cpp
switch: none (campaign-scoped guest Cell report lifetime invariant; no runtime disable switch)
signature:
docs:
related: BUG-1565, BUG-1793, BUG-1875
---

## Report
A guest reports a Cell diet on planet A. Load another campaign B in the same session with no stored history for
that guest. Starting at Creature, the guest cannot select a starting Cell card even when the host allows it.
Starting at Cell with the same diet, the guest suppresses the first report for B and can inherit the host card
if the diet never changes.

## Root cause
mods/coop/history.cpp:132-170 resets g_cell_sent at session end only. stage_pick_locked at 814-828 tests this
value even after receiving a fresh K_RECORD without earned or picked bits at 1158-1170.
send_cell_card_if_changed at 1041-1052 suppresses a matching value. The host independently loads per-world
records at 236-266. This is separate from the host store isolation in BUG-1793.

## Fix
Updated `mods/coop/history.cpp` to scope guest Cell diet report state to the active campaign:
- Reset `g_cell_sent`, `g_cell_sent_world`, `g_cell_grad_card`, `g_cell_grad_world`, `g_last_cell_card`,
  `g_prev_guest_mode`, and `g_cell_next` in both `WORLD_STATE("history.archetype")` and
  `SESSION_STATE("history.session")` so entering another campaign never suppresses an identical Cell diet
  report or leaks a stale Cell exit flush into Menu/campaign B.
- Added `guest_campaign_world()` (planet save CRC via `world_name::is_planet(modes::current_world_name())`)
  and `LIFECYCLE_HOOK` `history.cell_world_pre` / `history.cell_world_post` on `lifecycle::kWorldChange` to
  carry the optimistic Cell pick lock (`g_cell_grad_card` / `g_cell_grad_world`) strictly across a legitimate
  same-campaign `Cell -> (kLoad ->) Creature` graduation on the matching planet until host `K_RECORD` arrives
  or the campaign changes.
- Cleared the graduation carry on authoritative non-Cell `K_RECORD` (`apply_guest_record`) so a fresh empty
  host record in campaign B unlocks Cell picking even when A and B share the same planet name, while A's
  confirmed record stays locked via `kEarnedFlags[kCell]`.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan compiling production `mods/coop/history.cpp` (`tests/history_rivals_tests.cpp`); live Wine lab (`own_cards_store`) queued for integration pass.
switch: none (campaign-scoped guest Cell report lifetime invariant; no runtime disable switch)
- Pre-fix FAIL (ASan+UBSan `build/host/asan-ubsan/history_rivals_tests` `test_bug2181_guest_cell_card_campaign_scope`):
  7 FAILED across different-planet B Creature pick lock & identical-diet Cell report suppression, direct
  `lifecycle::reset(lifecycle::kWorld, true)` Creature pick & Cell report, same-planet-name B Creature pick
  after fresh `K_RECORD`, and A -> Menu unsent Cell card leak, while duplicate suppression inside A and
  same-campaign Cell -> Creature controls passed.
- Post-fix PASS (`4993142a`, ASan+UBSan `build/host/asan-ubsan/history_rivals_tests`):
  `history_rivals_tests: ALL PASSED`, covering identical diets in A and B (different and identical planet
  names), duplicate suppression in A and across Cell Editor, same-campaign Cell -> Creature and
  Cell -> kLoad -> Creature continuity, editor exit flush without menu leaks, clean `WORLD_STATE` residual
  check, and session reset.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `python3 tools/ratchet_lint.py`
  (0 problems), `python3 tools/re_lint.py` (0 problems), `python3 tools/docs_lint.py` (0 problems),
  `python3 tools/labimpact.py --check`, and `python3 tools/dep_cycles.py --forbid creations.cpp:species_line.cpp`.

## History
- 2026-12-29: Opened during the campaign review of main at c4c41e0d.
- 2026-12-30: Fixed in 4993142a on fix/l4b-world; verified pre-fix FAIL (7 failed) -> post-fix PASS in `tests/history_rivals_tests.cpp` (ASan+UBSan) and Windows cross-build.
- 2026-12-30: released in 0.8.16.
