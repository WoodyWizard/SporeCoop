---
id: BUG-2127
title: Space: a quick slot change can carry the old roster into the new store
status: fixed
kind: bug
stage: Space
reported: 2026-12-27
source: Local follow-up review and isolated regression checks
role: host
versions: 0.8.14 (main at 99cfca9b)
fixed_in: 0.8.15
branch: fix/coop-quality
commits: 3f2b8b79 67f4f3d3
tests: tests/store_tests.cpp, tests/space_tests.cpp, space_kept_key, space_save_change, space_kept_own_save, space_own_save
switch: none (portable pstore::StoreHost verified slot binding invariant; no runtime disable switch)
signature:
docs:
related: BUG-0941, BUG-1499
---

## Report
A rapid switch between two slots with the same planet name and same player can replace the second stored colony list with the first. The condition requires no intermediate observed store closure.

## Root cause
The one-second path poll in store.cpp:308-310 can leave the previous slot open across an anchor change. The new epoch imports its data at space_map.cpp:1027-1032. When the correct store opens, kept_disk.h:31-43 calls restore, which keeps existing values at space_kept.h:186-190.

## Fix
Implemented on `cq/w2-space-b` (`3f2b8b79`, lab `.spo` expectation update `67f4f3d3`) and integrated onto `fix/coop-quality`:
- Added portable `pstore::is_normalized_slot`, `pstore::world_of_game_key(std::string_view)`, and `pstore::StoreHost` in `mods/coop/player_store.h`, and wired `mods/coop/store.h` / `mods/coop/store.cpp` (`store::tick(std::string_view resolved_slot)`, `store::after_save(std::string_view resolved_slot)`, `store::unreadable()`, plus `world.cpp` / `coop.cpp` cycle removal `b42564ee`).
- Resolves and checks the full normalized `<slot>/<planet>` key on every transition and before import/save even inside the 1-second poll window while preserving a zero-allocation, zero-I/O steady-state fast path on the already-open verified slot (keeping 1 s backoff only for retrying unreadable files).
- Distinguishes first binding of an unresolved snapshot (`BoundUnresolved`), same-slot reopen (`ReopenedSameSlot`), same-slot new epoch with unchanged open serial (`ReloadedNewEpoch`, BUG-2111), actual slot change (`SwitchedSlot`), and unreadable/unresolved store states via `spacekept::disk_sync_from` / `disk_save_to` in `mods/coop/space_kept.h` and `mods/coop/kept_disk.h`.
- Holds imports and writes when slot identity is unresolved or unreadable, tags queued async writes with `(world, open serial, epoch)` and cancels stale writes on slot switch, preserves synchronous Save & Quit writes (BUG-2005), and refreshes/verifies the full slot in `mods/coop/space_map.cpp::host_disk_sync()` while binding `g_cities` to `(g_cities_serial, g_cities_world)`.

## Verification
- Baseline FAIL reproduced at `99cfca9b` / `91e4b347` (`out/review-main-99cfca9b/checks/slots.cpp`): rapid switch from `game3/example.spo` (111) to `game4/example.spo` (222) at 0.20 s without an observed menu persisted 111 into slot two (while 1.20 s retained 222).
- Unit PASS-after (ASan+UBSan): `tests/store_tests.cpp` (`test_slot_binding_bug2127`) and `tests/space_tests.cpp` verify A/111 vs B/222 at 0.2 s and 1.2 s (both colony IDs and city layouts across two saves and independent reloads), slot switch without epoch change (`SwitchedSlot`), BUG-2111 unchanged open serial reload, first binding of unresolved snapshot, same-slot reopen preserving live session data, menu return, unresolved/no-path hold, read failure recovery, and deferred write cancellation on switch while preserving synchronous Save & Quit.
- Live lab PASS:
  - `out/lab/20261228-014250`: `space_kept_key` and `space_save_change` PASSED (asserting verified normalized slot binding on host store and kept disk backend).
  - `out/lab/20261228-021924`: `space_kept_own_save` and `space_own_save` PASSED.
- Unrun live edge: a live synthetic 0.2 s same-name slot switch without an observed menu was not executed in Wine (gameplay reachability of sub-second menu-less slot switching is not established); that exact edge is verified FAIL->PASS on production `pstore::StoreHost` and `spacekept::disk_sync_from` in `tests/store_tests.cpp` and `tests/space_tests.cpp`.

## History
- 2026-12-27: Opened during follow-up review of main at 99cfca9b. No live gameplay verification or fix yet.
- 2026-12-28: Implemented B1 verified slot binding (`pstore::StoreHost`, `store::tick/after_save(resolved_slot)`, `spacekept::disk_sync_from`) on `cq/w2-space-b` (`3f2b8b79`, `67f4f3d3`); unit tests and Windows build pass.
- 2026-12-28: Closed as `fixed` (`unreleased`) on `fix/coop-quality` after live lab PASS (`out/lab/20261228-014250`, `out/lab/20261228-021924`), noting the unrun live synthetic 0.2 s same-name slot-switch edge.
- 2026-12-28: released in 0.8.15.
