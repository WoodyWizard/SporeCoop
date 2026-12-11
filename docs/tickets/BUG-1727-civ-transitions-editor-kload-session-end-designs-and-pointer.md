---
id: BUG-1727
title: "Civ Transitions & Lifetime: civ_editors kLoad wipe, kSessionEnd own_designs & applied species/designs leaks, g_bld_rekeyed ABA & unreset containers, held planner raw city*"
status: fixed
kind: bug
stage: Civ
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, Late Stages (Civ, Space, Squadron, GA), Wave 1 + Wave 2 Verified)
role: both
versions: 0.8.7.2
fixed_in: 0.8.7.3
branch: main
commits: 3ac8524b
tests: make test, rivals_civ, rivals_civ_spec_sw
switch:
signature:
docs:
related: BUG-1699, BUG-1701
---

## Report
Four verified transition, lifecycle-reset, and raw-pointer ABA bugs in Civilization stage:
1. **[HIGH - `civ_editors.cpp` `kLoad` WIPE (`BUG-1701` SIBLING)] `mods/coop/civ_editors.cpp:437-469` (`CIV-09`):** Entering/exiting Civ Outfitter, Building, or Vehicle Editor passes briefly through `modes::kLoad`. Lines `440-443` wipe `g_last_stage_civ` and `g_rivals_pending_outfit` on any mode other than `kCiv`/`kEditor`/`kEdit`, and line `467-468` clears `g_own_open` on `kLoad`. This drops Guest's Civ Rivals outfit return, breaks `own_outfit_open()` part-list waiver, and causes Together-mode outfitter returns to overwrite the shared civ species locally.
2. **[HIGH - `kSessionEnd` `connected()==false` RACE & UNRESTORED RIVAL DESIGNS/SPECIES] `mods/coop/civ.cpp:5285`, `mods/coop/civ_own_designs.cpp:127, 386-405`, `mods/coop/civ_rivals.cpp:1295, 1581-1582, 1632-1685` (`CIV-17`):**
   - `session_glue.cpp` and `coop.cpp` call `g_sess.leave()` BEFORE firing `kSessionEnd`. Inside `own_designs_session_end()` -> `player_vehicles()`, `civ_rivals::active()` returns `false` (requires `connected()`), so Guest Rival nations' vehicles are skipped and foreign design keys stay baked into Host's save.
   - `civ_rivals.cpp::reset_state()` clears `g_applied_designs` and `g_applied_species` without restoring `orig` on Host (`restore_perspective()` returns early when `!g_swap_applied`), and `kPlayerLeave` (`line 1632`) skips restore when Host is in an Editor (`mode != kCiv`) or on Guest 1 when Guest 2 disconnects (`!is_host()`).
3. **[MEDIUM - `g_bld_rekeyed` RAW `void*` ABA & UNRESET CONTAINERS] `mods/coop/civ_guest.cpp:682, 742-764, 902`, `mods/coop/civ.cpp:2168`, `mods/coop/civ_host.cpp:646`, `mods/coop/civ_arrival.cpp:160, 583-594`, `mods/coop/civ_influence.cpp:169-170` (`CIV-21`, `C4-5`):** `g_bld_rekeyed` stores raw `void*` without `object_serial` and never prunes destroyed buildings (ABA rewrites a new building's key on save/session-end); `g_away_capture_sent`, `g_host_offslot_seen`, `g_wait_design`, `g_unpause_due_at`, and `g_host_relays`/`g_rx_at` are not cleared across session/world transitions.
4. **[MEDIUM - `g_held_planner_syncs` RAW `void* city` WITHOUT `LiveRef`] `mods/coop/civ.cpp:4485-4496, 4530-4531, 4787-4795` (`C4-4`):** Stores raw `void* city` while Host's planner is open and checks only `city_listed(city)` on drain without verifying object serial; address reuse applies the planner diff to the wrong city.

## Root cause
Missed `kLoad` mode in `civ_editors.cpp`, `connected()` dependency inside `kSessionEnd` cleanup, incomplete restore guards in `civ_rivals.cpp`, and raw pointer tracking without `LiveRef`/serials or lifecycle resets.

## Fix
- Preserve `g_last_stage_civ`, `g_rivals_pending_outfit`, and `g_own_open` across `modes::kLoad` in `civ_editors.cpp`.
- Iterate `all_vehicles()` in `own_designs_session_end()`; extract `restore_applied_for_player(pid, gc)` in `civ_rivals.cpp` and run it unconditionally on `kSessionEnd` and `kPlayerLeave` (both Host and Guest 1, and deferring if Host is currently in an Editor).
- Add `uint32_t serial` to `BldRekey` (checking `object_serial` and pruning dead entries), store `game::LiveRef` in `HeldPlannerSync`, and clear all 6 unreset Civ containers on `kSessionEnd`/`kWorldChange`.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (rivals_civ, rivals_civ_spec_sw (20261210-200837), 0 faults).
- Unit tests in `tests/civ_tests.cpp`; `ratchet_lint` clean.
- Live SPORE-lab `civ_away_ground` and `rivals_civ` (Editor round-trip + Guest disconnect/session-end save inspection).

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
