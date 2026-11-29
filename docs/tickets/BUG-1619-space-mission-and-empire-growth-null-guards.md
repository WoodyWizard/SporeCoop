---
id: BUG-1619
title: Space Rivals null GetActivePlanet fault storm at 0x00FEF1A2 and null star crash at 0x00FEB3C1
status: fixed
kind: crash
stage: Space
reported: 2026-11-29
source: Space Rivals AI playtest (20261128-230004 guest1 772k faults, guest3 0x8C fault)
role: guest
versions: 0.8.2.7
fixed_in: 0.8.2.8
branch: main
commits: d1fcf3fc
tests: coop_v0828_guards, make test
signature: dc04aee5:0x00FEF1A2 read 0x0000013C (MissionCtrl_CheckHomeworldMission) and 0x00FEB3C1 read 0x0000008C (EmpireGrowth_ExpandStar)
switch: space.mission_and_growth_guards
docs: docs/re/space.md
related: BUG-1567 BUG-1617
---

## Report
During the 6-hour 4-player Space Rivals AI playtest (`out/ai-playtest/20261128-230004`):
1. `guest1` hit a 772,831-fault storm at `0x00FEF1A2` (`Simulator::cMissionManager::ChooseMission+0x5E2`, `data=0x0000013C`), aborting `LandOnActivePlanet` and cascading into `0x00FE100E`/`0x00FDBDF2`/`0x00FE3A53` faults, stuck pause `04D02E35=1`, and a stuck `LoadGame` state on reconnect.
2. `guest3` hit `0xC0000005` at `0x00FEB3C1` (`SporeCoop::cEmpireGrowth_Expand+0x1FB1`, `data=0x0000008C`).

## Root cause
1. `SporeCoop::MissionCtrl_CheckHomeworldMission` (`0x00FEEFD0`, `thiscall`, `ret 4`) calls `Simulator::GetActivePlanet()` (`0x01021110`) at `0x00FEF19D` and unconditionally reads `[eax+0x13C]` at `0x00FEF1A2` without a null check.
2. `SporeCoop::EmpireGrowth_ExpandStar` (`0x00FEB3A0`, `thiscall`, `ret 8`) passes a null `cStarRecord*` into `0x00C30A30` (`lea eax, [ecx+0x88]` -> `0x88`) and immediately dereferences `[eax+4]` (`0x8C`) at `0x00FEB3C1`.

## Fix
- Added `COOP_FIX("space.mission_and_growth_guards", "BUG-1619", ...)` in `mods/coop/gamefixes.cpp`:
  - Hooked `SporeCoop::MissionCtrl_CheckHomeworldMission` (`0x00FEEFD0`) to return cleanly if `SporeCoop::Space_GetActivePlanet()` (`0x01021110`) is null or unreadable.
  - Hooked `SporeCoop::EmpireGrowth_ExpandStar` (`0x00FEB3A0`) to return cleanly if `starRecord` is null or unreadable.

## Verification
- PASS run: `SPORE_LANE=4 python3 tools/tests/coop_v0828_guards.py` (`coop.spacenullguard probe` exercised both hooked functions directly with null active planet / null star: `mission_guarded=2`, `expand_guarded=2`, 0 faults).
- FAIL run: reproduced pre-fix in Space Rivals AI playtest `20261128-230004` (`guest1`: 772,831 caught faults at `0x00FEF1A2` reading `0x13C`; `guest3`: `0xC0000005` at `0x00FEB3C1` reading `0x8C`).
- Unit tests and linters: `make test` PASS.
