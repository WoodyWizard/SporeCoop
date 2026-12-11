---
id: BUG-1728
title: "Civ Hardening: Present-thread deferrals (comm/surrender/turrets), g_capture_for SEH guard, and missing wire isfinite/bounds/authority checks"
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
related: BUG-1700, BUG-1702
---

## Report
Three verified Civilization thread-safety, SEH-guard, and hostile-wire validation gaps (siblings of `BUG-1700` and `BUG-1702`):
1. **[HIGH - HEAVY CIV SIMULATOR MUTATORS IN `Present`] `mods/coop/civ_rivals.cpp:2177-2316, 3809`, `mods/coop/civ.cpp:3566-3581, 5041-5071` (`C5-3`):** `host_apply_comm_action` (`a_CityCaptureFromTalk`, `a_CivRespondTrade`, `a_CivFinishBuyCity`), `kCmdCommSurrender`, and `guest_turrets` (`a_RemoveTurret`, `a_PlaceTurretSlot`, `o_AddTurret`) run synchronously inside `on_message` (`SK_EV_FRAME` / D3D9 `Present`), mutating Simulator city ownership and spawning/destroying 3D models inside `Present`.
2. **[HIGH - MISSING WIRE VALIDATION & AUTHORITY ACROSS 8 CIV HANDLERS] `mods/coop/civ_host.cpp:1471, 1484, 1515-1521`, `mods/coop/civ_guest.cpp:946, 973, 1005-1009, 1074-1077`, `mods/coop/civ_shots.cpp:449-450`, `mods/coop/civ.cpp:3482-3486, 4187-4197, 4757-4763, 4839-4840`, `mods/coop/civ_influence.cpp:218-228` (`CIV-16`, `C6-3`, `C6-6`):**
   - `CMD_MOVE` and `CMD_ORDER` lack `std::isfinite` checks on `x, y, z` / `t.pos` and range checks on order `type`.
   - `guest_veh_kin` checks `pos`/`rot` finite (`950-952`) but misses `std::isfinite` on `vel` (`946, 973`); `guest_state` (`1005-1009`) lacks `std::isfinite` on `pos`/`rot`/`hp` and `purpose <= 2 && loco <= 2` bounds.
   - `guest_shots` (`449-450`) checks `std::isfinite(s.at.x)` only, omitting `at.y/z` and `tpos.x/y/z`.
   - `guest_turrets` (`3482-3486`) lacks `std::isfinite` on turret positions and an upper cap (`n <= 40`).
   - `read_space_build` (`4187-4197`) lacks `std::isfinite` on `cp`/`p` and `type_for_noun(sb.noun)` whitelist.
   - `kCmdNameAnthem` (`4839-4840`) in Together mode checks `cpol == pol_of(player_civ())` without verifying `owner_of_city(city) == from` for city renames or restricting civ name/anthem overwrites.
   - `guest_influence` (`218-228`) breaks out of the `nf`/`np` loops at `64` without failing or skipping remaining bytes, desyncing the `Reader`.
   - `host_apply_planner_sync` (`4757-4763`) passes arbitrary 32-bit `ao.prop_id` and `ws` to `cOrnament_SetModel` and `walls->vt[0x60/4]`.
3. **[MEDIUM - UNGUARDED MANUAL `g_capture_for` SEH FLAG] `mods/coop/civ_rivals.cpp:2253-2259`, `mods/coop/civ.cpp:5060-5066` (`C5-6`):** `g_capture_for` is saved/restored manually around `a_CityCaptureFromTalk`; a Win32 SEH unwind leaves `g_capture_for = from` permanently, misattributing all future Host captures.

## Root cause
Post-v0.8.7 `BUG-1700` and `BUG-1702` passes missed these remaining Civ message handlers and manual state toggles.

## Fix
- Defer `host_apply_comm_action`, `kCmdCommSurrender`, and `guest_turrets` mutations via `H->run_outside_frame` with `LiveRef` + `stage_epoch(modes::kCiv)`.
- Add RAII restore + top-of-frame sanity reset (`g_capture_for = -1`) in `civ::tick()`.
- Add `net::finite3`/`std::isfinite`, bounds (`purpose/loco <= 2`, `order type <= 11`, `turrets n <= 40`, reject `nf > 64 || np > 64`), `type_for_noun` whitelist, Together city-owner check on `kCmdNameAnthem`, and ornament/wall style validation across all 8 decoders/handlers.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (rivals_civ, rivals_civ_spec_sw (20261210-200837), 0 faults).
- Extend `tests/fuzz_decoders.cpp` for all 8 Civ wire decoders; run `unit-fuzz`, `test-asan`, `test-tsan`, and live `civ`/`rivals_civ` lab suites.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
