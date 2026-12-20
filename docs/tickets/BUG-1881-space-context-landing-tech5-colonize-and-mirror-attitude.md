---
id: BUG-1881
title: Space: unguarded Space_GetCurrentContext/land/colonize crashes and missing partner mirror attitude hook
status: fixed
kind: bug
stage: Space
reported: 2026-12-18
source: PR and fork forensic audit (v0.8.8.7)
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch:
commits: 9258f041
tests: make test, binary_truth_check, space_diplomacy, space_allies_own, space_coop
signature:
docs:
related: BUG-0543
---

## Report
Four Space Stage crash and diplomacy defects remained in v0.8.8.7:
1. `spacecoop.cpp` (`land`, `takeoff`), `space_allies.cpp` (`context()`, `active_planet_record()`), and `space_map.cpp` (`context()`) called `Space_GetCurrentContext` / `Space_GetActivePlanet` without verifying `in_space()`, risking access violations outside Space Stage.
2. `spacecoop.cpp` `land` (also used by live Armada contract "Land" actions) did not verify ship arrival (`u+0x74C`) or `CanLandOnActivePlanet`, risking `GetHeight` crashes on gas giants or while mid-flight.
3. `coop.space map colonize` allowed firing the colony tool on an already-colonized tech-5 planet (`+0x194 == 5`), crashing 3 s later in `GetSpeciesProfile+0x12`.
4. `space_diplomacy.cpp` lacked a guard on `h_Break` and did not hook `Empire_AttitudeCheck` (`0x01013370`) for partner mirror empires.

## Root cause
Missing `in_space()`, ship-arrival (`+0x74C`), `CanLandOnActivePlanet`, and planet tech-level (`+0x194 == 5`) checks, plus unhooked `Empire_AttitudeCheck` (`0x01013370`).

## Fix
- `data/symbols/overrides_dc04aee5.sym`: added binary-verified `SporeCoop::Empire_AttitudeCheck=0x01013370`.
- `mods/coop/spacecoop.cpp`: guarded `land` and `takeoff` on `in_space()`, and required `u+0x74C != 0` plus `cSimulatorPlayerUFO_CanLandOnActivePlanet` before landing.
- `mods/coop/space_allies.cpp` & `mods/coop/space_map.cpp`: guarded `context()` and `active_planet_record()` on `spaceext::in_space()`; blocked `coop.space map colonize` when active planet record `+0x194 == 5`.
- `mods/coop/space_diplomacy.cpp`: guarded `h_Break` and hooked `SporeCoop::Empire_AttitudeCheck` (`COOP_FIX("space.mirror_attitude", "BUG-1881")`) for partner mirror empires.

## Verification
- no-fail-run: binary-verified `0x01013370` (`ret 8`, `thiscall`) on GOG 2024 `SporeApp.exe`, and verified live Space landing, colony placement, shared allies, and Space diplomacy across two instances with 0 faults.
- PASS `make all test-win`, `make test`, `binary_truth_check.py`, and `SPORE-lab` `space_diplomacy` (`out/lab/20261218-213100`), `space_allies_own` (`out/lab/20261218-213342`), `space_coop` (`out/lab/20261218-213745`).

## History
- 2026-12-18: identified during full PR and fork forensic audit against v0.8.8.7, fixed in `9258f041`, and verified with unit tests and live `SPORE-lab` Space runs.
- 2026-12-19: released in 0.8.9.
