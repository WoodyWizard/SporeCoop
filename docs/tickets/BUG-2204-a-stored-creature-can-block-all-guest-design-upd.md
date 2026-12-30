---
id: BUG-2204
title: A stored creature can block all guest design updates in Space
status: fixed
kind: desync
stage: Space
reported: 2026-12-29
source: Local campaign review, review/main-c4c41e0d
role: guest
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4b-world
commits: c0e7d4f1
tests: tests/species_tests.cpp
switch: none (Space design publication decoupled from planet-gated creature restore; no runtime disable switch)
signature:
docs:
related: BUG-1669, BUG-1848, BUG-1867
---

## Report
In Space Together, a guest whose saved species line includes a Creature choice can edit a building or vehicle
locally and appear ready for sync, yet no updated row or bundle is sent while remaining in Space.

## Root cause
mods/coop/species_line.cpp:1062-1078 defers a nonzero stored Creature until in_host_planet_stage. The predicate
at 695-700 explicitly excludes Space. own_tick at 744-753 returns before processing any design if this
restoration remains pending. Meanwhile own_ready at 431 and set_design at 547-569 can succeed.
designs.cpp:738-751 treats this as a successful sync and remembers the new design.

## Fix
Updated `mods/coop/species_line.cpp`:
- In `own_tick()`, kept `creations::restore_world_creature(g_stored_creature)` strictly gated to
  `in_host_planet_stage()`, and only returned early when `game::mode_id() != modes::kSpace` (preserving the
  BUG-1848 / BUG-1867 non-Space hot-join elsewhere guard) so independent Space design packing, bundle sends,
  and row publication advance normally while Creature restoration stays deferred.
- Added `effective_own_creature()` (used in `own_ref()` and `own_tick()`) to retain the deferred
  `g_stored_creature` identity in `g_own.creature` during Space instead of overwriting it with an unrelated
  local creature or zero before returning to a matching host planet stage.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan compiling production `mods/coop/species_line.cpp` (`tests/species_tests.cpp`); live Wine lab (`space_save_change`) queued for integration pass.
switch: none (Space design publication decoupled from planet-gated creature restore; no runtime disable switch)
- Pre-fix FAIL (ASan+UBSan `build/host/asan-ubsan/species_tests` `test_bug2204_space_design_publication_with_stored_creature`):
  2 FAILED: Space join with stored Creature 42 queued 0 bundles and 0 rows across 60 Space ticks after
  `set_design(99, {101, 1, 1})`, while the stored Creature 0 control passed.
- Post-fix PASS (`c0e7d4f1`, ASan+UBSan `build/host/asan-ubsan/species_tests`):
  `species_tests: all passed`, verifying Space joins with Creature 42 and Creature 0 both queue 1 bundle and
  1 row (preserving `creature == 42` in the published row without restoring in Space), returning to elsewhere /
  host-left / a different planet never restores Creature 42, returning to the matching host planet in Civ
  restores Creature 42 exactly once, and non-Space hot-join elsewhere still holds restoration and sends.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `python3 tools/ratchet_lint.py`
  (0 problems), `python3 tools/re_lint.py` (0 problems), `python3 tools/docs_lint.py` (0 problems),
  `python3 tools/labimpact.py --check`, and `python3 tools/dep_cycles.py --forbid creations.cpp:species_line.cpp`
  (PASS: 0 edges).

## History
- 2026-12-29: Opened during the campaign review of main at c4c41e0d.
- 2026-12-30: Fixed in c0e7d4f1 on fix/l4b-world; verified pre-fix FAIL (2 failed) -> post-fix PASS in `tests/species_tests.cpp` (ASan+UBSan) and Windows cross-build.
- 2026-12-30: released in 0.8.16.
