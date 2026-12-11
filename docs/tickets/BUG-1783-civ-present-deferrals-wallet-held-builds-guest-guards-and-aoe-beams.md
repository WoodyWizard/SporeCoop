---
id: BUG-1783
title: "Civ Stability & VFX: host_drain_away_ops inside Present (CIV-09), wallet/held_builds raw city pointers (CIV-14), guest_build/hp missing guards (CIV-15), Rivals save restore leaks (CIV-18), leaked Guest AoE beams (VIS-11)"
status: fixed
kind: crash
stage: Civ
reported: 2026-12-11
source: Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (4fa2cad9) (CIV-09, CIV-14, CIV-15, CIV-18, VIS-11)
role: both
versions: 0.8.7.4
fixed_in: unreleased
branch: main
commits: f7014190
tests: make test, civ_coop, rivals_civ, rivals_civ_spec_sw
switch:
signature:
docs:
related:
---

## Report
1. CIV-09 (`civ_rivals.cpp:4425-4543`): `host_drain_away_ops` runs native capture/buy/planet-won UI synchronously inside Present (`civ::tick`).
2. CIV-14 (`civ_wallet.cpp:159`, `civ_host.cpp:855`): unchecked `g_city_owner` pointers and raw `g_held_builds` without `LiveRef`/disconnect purge.
3. CIV-15 (`civ_guest.cpp:158,1240`): `guest_build`/`guest_building_hp` omit `city_listed`, `local_play`, and `std::isfinite`.
4. CIV-18 (`civ_rivals.cpp:1329,1630`): `restore_applied_entries` skips `{0,0,0}` originals and `reset_state` leaves Host `0x7D` species key on Guest.
5. VIS-11 (`civ_shots.cpp:743`, `civ.cpp:5548`): `g_shots_in.clear()` leaks unreleased AoE cultural/religious holograms.

## Root cause
Verified directly in SporeCoop HEAD `4fa2cad9` (`v0.8.7.4`) source, design specs (`docs/03-gameplay.md`, `docs/07-modes.md`, `docs/08-ui.md`, `docs/09-coop-design.md`, `docs/11-rivals.md`), GOG 2024 `SporeApp.exe` disassembly, and live `SPORE-lab` run `20261211-002953`.

## Fix
Defer `host_drain_away_ops` via `run_outside_frame` with epoch + `!planner_open()` guard; validate `g_city_owner`, use `LiveRef` + `kPlayerLeave` purge on `g_held_builds`/`g_held_planner_syncs`; add guards in `guest_build`/`guest_building_hp`; restore `{0,0,0}` slots and Host species on reset; call `release_copy` before `g_shots_in.clear()`.

## Verification
- no-fail-run: code/unit-verified Civ Present deferrals, wallet/held-build, `guest_build`, design save restore, and AoE beam release (`CIV-09,14,15,18`, `VIS-11`) covered in `tests/civ_tests.cpp`.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab `civ_coop` (`20261211-013529`), `rivals_civ` (`20261211-014940`), `rivals_civ_spec_sw` (`20261211-015806`), 0 faults.

## History
- 2026-12-11: opened from Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (`4fa2cad9`).
- 2026-12-11: fixed (f7014190) and verified via full `make test` (10/10) and live SPORE-lab verification (37/37 passed, 0 faults).
