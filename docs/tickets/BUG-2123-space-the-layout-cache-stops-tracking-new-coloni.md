---
id: BUG-2123
title: Space: the layout cache stops tracking new colonies after 200 distinct planets
status: fixed
kind: bug
stage: Space
reported: 2026-12-27
source: Local follow-up review and isolated regression checks
role: host
versions: 0.8.14 (main at 99cfca9b)
fixed_in: 0.8.15
branch: fix/coop-quality
commits: f5c34e1d 67f4f3d3
tests: tests/space_tests.cpp, tests/store_tests.cpp, space_editor_colonies, space_colony_rejoin, space_colony_crash
switch: none (portable spacelogic::ColonyLayoutCache and atomic pstore snapshot staging; no runtime disable switch)
signature:
docs:
related: BUG-1151, BUG-1578
---

## Report
Colonies above the first 200 can be saved without cities. Even one new colony can miss its layout if older colonies already occupy the cache.

## Root cause
The receiving path limits the per-player map to 200 entries in space_map.cpp:535,2282. The roster and multipart storage can handle more. Entries outside the current roster continue to occupy the cache.

## Fix
Implemented on `cq/w2-space-b` (`f5c34e1d`, lab query update `67f4f3d3`) and integrated onto `fix/coop-quality`:
- Added portable `spacelogic::ColonyLayoutCache` in `mods/coop/space_logic.h` aligning active per-player layouts with the full supported colony roster (`kActiveLayoutsPerPlayerMax = 250`), with bounded staging (`kStagedLayoutsPerPlayerMax = 256`) and an explicit per-player byte budget (`kMaxLayoutBytesPerPlayer = 4 MiB`), while preserving separate partner (`kMaxPartnerCitiesPerOwner = 200`) and shared-apply queue (`kMaxSharedApplyQueue = 200`) limits in `mods/coop/space_map.cpp`.
- Early layouts arriving before roster acceptance enter bounded staging; obsolete planet IDs are pruned and matching staged layouts promoted ONLY once a complete authoritative roster is accepted (`reconcile_roster`, never while restoring or on partial/missing-last-part rosters).
- Added explicit checked packing (`spacelogic::pack_city_records_checked` returning `RecordLimitExceeded` / `TooManyParts` instead of silently stopping at 16 parts) and atomic multi-record snapshot staging (`spacelogic::stage_commit_space_colonies`) so all linked `space.colonies` and `space.cities*` records and the full encoded 8 MiB store limit are validated before mutating the live store.
- Added in-memory snapshot rollback on `WritePrep::TooLarge` in `pstore::StoreHost::after_save` (`mods/coop/player_store.h`) and `mods/coop/store.cpp`, plus rate-limited failure notices (`pstore::NoticeLimiter`) allowing subsequent valid saves to recover cleanly.

## Verification
- Baseline FAIL reproduced at `99cfca9b` / `91e4b347` (`out/review-main-99cfca9b/checks/snapshot.cpp`): 201 and 249 colonies persisted only 200 city layouts, and replacing a 200-entry roster with 1 new planet persisted 1 colony ID with 0 layouts.
- Unit PASS-after (ASan+UBSan): `tests/space_tests.cpp` verifies 199/200/201/249/250 colonies (ID counts, layout counts, and decoded city names), replacing 200 and 250 old planets with 1 new planet (1 matching layout, stale overflow parts erased), reordered/duplicate layouts, restoring guard, legitimate empty roster, multi-player isolation, 16-vs-17 parts explicit refusal, 256 KiB record boundary, atomic rollback on player failure, and recovery. `tests/store_tests.cpp` (`test_atomic_limits_and_recovery_bug2123`) verifies 256 KiB and 8 MiB boundaries (below, at, above), previous file and in-memory snapshot preservation, rate-limited notices, and later valid save recovery.
- Live lab PASS:
  - `out/lab/20261228-014250`: `space_colony_rejoin` and `space_colony_crash` PASSED (reconciled layouts and zero store write failures).
  - `out/lab/20261228-021924`: `space_editor_colonies` PASSED (including post-reconcile status query after `67f4f3d3`).

## History
- 2026-12-27: Opened during follow-up review of main at 99cfca9b. No live gameplay verification or fix yet.
- 2026-12-28: Implemented B2 full-roster layout cache, bounded staging, and atomic multipart snapshot staging on `cq/w2-space-b` (`f5c34e1d`, `67f4f3d3`); unit tests and Windows build pass.
- 2026-12-28: Closed as `fixed` (`unreleased`) on `fix/coop-quality` after live lab PASS (`out/lab/20261228-014250`, `out/lab/20261228-021924`).
- 2026-12-28: released in 0.8.15.
