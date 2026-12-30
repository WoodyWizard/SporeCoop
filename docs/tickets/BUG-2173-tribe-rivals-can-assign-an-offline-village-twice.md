---
id: BUG-2173
title: Tribe Rivals can assign an offline village twice after six automatic spawns
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-29
source: Local review of Tribe Rivals
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l5b-adopt
commits: 30e24f83
tests: tests/tribe_rivals_tests.cpp
switch: none (offline village reservation invariant; no runtime disable switch)
signature:
docs:
related: BUG-1580, BUG-1621, BUG-2168
---

## Report
Once the host reaches the automatic NPC formation limit, a new Tribe Rivals player can take the village of a disconnected player if no unreserved village is available. The initial owner's claim stays on record but the new assignment changes the village's food and hut tier. The original player cannot reclaim the occupied village on return.

## Root cause
The leave hook in mods/coop/tribe_rivals.cpp:5492-5507 reserves the village by stable key. The fresh assignment path at 4604-4615 normally marks such villages as taken. At g_auto_form_count >= 6 it retries on the original unfiltered site list. This bypasses the reservation tested in tests/tribe_rivals_tests.cpp:959-970.

The fallback is treated as a fresh takeover at 4631-4640. record_stored_assign updates by player key only (4469-4483), leaving two claims on one village. The food and hut reset then operate on the returning player's village. This path needs no adoption command or failed write.

## Fix
Kept offline village reservations effective regardless of the 6-formation budget across `mods/coop/tribe_rivals_logic.h` and `mods/coop/tribe_rivals.cpp`:
- Added `VillagePickResult` and `select_guest_tribe_site(...)` in `mods/coop/tribe_rivals_logic.h` to resolve a guest's own persisted claim first and otherwise pick strictly from unreserved eligible sites, reporting `waiting=true` and `reserved_blocked` when no free site remains.
- Extracted `assign_guest_tribe_from_sites(...)` in `mods/coop/tribe_rivals.cpp` using `select_guest_tribe_site(...)` and removed the `g_auto_form_count >= 6` unfiltered fallback that bypassed offline reservations.
- Added per-slot `g_waiting_village[]` state (cleared on assignment, slot reuse, player leave, and runtime reset), logged exhausted-budget waiting transitions once, and surfaced waiting slots in `status_summary()`.

## Verification
- Pre-fix FAIL (`b6f1ea77` + test slice, ASan+UBSan):
  - `tests/tribe_rivals_tests.cpp` (`test_offline_reservation_budget_boundary_bug2173`): `24 FAILED` against the unfixed production `assign_guest_tribe_from_sites` path. At budget 5 with no free site the newcomer waited and village 101 kept 264 food and tier 2; at budgets 6 and 7 (and with a pol-shifted position reservation) the newcomer stole reserved village 101, added a duplicate claim, reset food from 264 to 40 and tier from 2 to 0, and blocked the returning owner from reclaiming 101.
- Post-fix PASS (`30e24f83`, ASan+UBSan): `tribe_rivals_tests: all passed` and `store_tests: all passed`, verifying budgets 5, 6, and 7 with no free site (occupied 202 + reserved 101), budgets 5 and 6 with a free unreserved site 202, returning-owner reclaim of 101 with 264 food and tier 2 intact and exactly one claim, position-based reservation at budget 6, waiting state surfacing, and waiting recovery once a later free village 303 appears.
- Build and static checks: `make -j$(nproc)` (0 warnings under `-Werror`), `python3 tools/ratchet_lint.py` (0 problems), `python3 tools/re_lint.py` (0 problems), `python3 tools/docs_lint.py` (0 problems), `python3 tools/labimpact.py --check` (0 unclassified), `python3 tools/refactor_oracle.py --verify` (PASS), `python3 tools/dep_cycles.py --forbid store.cpp:world.cpp` (PASS: absent).
- switch: none (offline village reservation invariant; no runtime disable switch)
- no-fail-run: live Wine lab control (`rivals_tribe`) pending; pre-fix FAIL and post-fix PASS proved via native ASan+UBSan unit test exercising production `tribe_rivals.cpp` `assign_guest_tribe_from_sites`, `record_stored_assign`, and `tribe_rivals_logic.h` picker/normalization.

## History
- 2026-12-29: Opened from the review of c4c41e0d with isolated controls.
- 2026-12-30: Fixed in 30e24f83 on fix/l5b-adopt; verified pre-fix FAIL -> post-fix PASS in `tests/tribe_rivals_tests.cpp` (ASan+UBSan) and Windows cross-build.
- 2026-12-30: released in 0.8.16.
