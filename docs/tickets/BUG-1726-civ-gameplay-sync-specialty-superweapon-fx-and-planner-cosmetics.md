---
id: BUG-1726
title: "Civ Gameplay Sync: non-capital city specialty sync, guest_sw_fx delayed tool & SW 1 hostility leak, planner ornament moves & building rotations"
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
related: BUG-1664, BUG-1676, BUG-1698
---

## Report
Three verified Civilization stage visual and simulation desync bugs:
1. **[HIGH - NON-CAPITAL CITY SPECIALTY NEVER SYNCED] `mods/coop/civ_host.cpp:1080-1088`, `mods/coop/civ_guest.cpp:466-522`, `mods/coop/civ.cpp:2545-2568`, `mods/coop/civ_rivals.cpp:1454-1487` (`CIV-11`):** `MSG_CIV_STATE` omits `cCity + 0x540` (`kCitySpecialty`), and `SK_ASSIGN` syncs only starting capitals. When Host converts a captured city's specialty or Guest 1 converts via `kCmdSpecialty`, other Guests retain stale specialties/icons/planner rules while Host spawns vehicles of the new specialty.
2. **[HIGH - `guest_sw_fx` DELAYED LIVE TOOL & UNHOOKED SW 1 HOSTILITY] `mods/coop/civ_shots.cpp:125-164` (`CIV-15`):** `guest_sw_fx` invokes `a_LaunchTargetedSW(city, sw_type, pt)` (`0x00BDC2F0`) under `callguard::Hold fx(g_in_guest_sw_fx)`. `objdump` (`0x00BDC405..0x00BDC48B`) proves `a_LaunchTargetedSW` fires a live tool whose delayed detonation/healing/conversion/debuff effects execute seconds later after `g_in_guest_sw_fx == false`, AND for `sw_type == 1` (Gadget Bomb) loops all civs calling unhooked `ApplyRelationship(other_pol, launcher_pol, 0x05776D99, 1.0f)`, mutating Guest's local diplomacy with every nation on the planet.
3. **[MEDIUM - PLANNER ORNAMENT MOVES & BUILDING ROTATIONS LOST] `mods/coop/civ.cpp:1386-1396, 1451-1468, 4583-4596` (`CIV-20`):** `PlannerSnap` diffs ornaments only by pointer presence (moving an ornament preserves its `cOrnament*`, producing zero diff) and omits building orientation/yaw (rotating a building produces zero diff, and moves reset yaw to default).

## Root cause
Omitted specialty field in city snapshots, calling gameplay-mutating `a_LaunchTargetedSW` for visual-only FX replay, and pointer-only / position-only planner diffing.

## Fix
- Pack `uint8_t specialty` per city into `MSG_CIV_STATE` (`civ_host.cpp:1080`) and apply `a_SetSpecialty(c, spec, 0)` in `guest_cities` (`civ_guest.cpp:466`) on mismatch.
- In `guest_sw_fx`, replay SW 1 via direct `cToolManager::FireTool` (bypassing the `0xBDC412` diplomacy loop) or suppress `ApplyRelationship` while `g_in_guest_sw_fx` is active, and suppress local non-authoritative superweapon healing/conversion/debuff side effects on Guest.
- Compare ornament `(prop_id, pos)` distance (> 0.5m emits remove + add) and carry building spatial orientation/yaw in `PlannerSnap`/`PlannerBuildItem`/`PlannerMoveItem`, applying via spatial `SetOrientation` after `build_in_city`.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (rivals_civ, rivals_civ_spec_sw (20261210-200837), 0 faults).
- Unit tests in `tests/civ_tests.cpp` for ornament move diffing and building yaw round-trip.
- Live SPORE-lab `civ` and `rivals_civ` runs checking specialty conversion visibility across 3 players and SW 1 diplomacy stability on Guest.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
