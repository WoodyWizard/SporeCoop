---
id: BUG-1664
title: "Civ: superweapon SW 5/8 global launch hooks, all 12 SW visual FX, SW 1/2 hostility 0x05776D99, and City Planner ornaments/walls/anthem"
status: open
kind: desync
stage: Civ
reported: 2026-12-09
source: Pass 3 exhaustive unhooked-actions census of 0x00BE5D30, 0x00BDC4A0, 0x00BE4550, civ_shots.cpp, 0x00D130D0
role: both
versions: 0.8.6
fixed_in:
branch:
commits:
tests:
switch:
signature:
docs:
related: BUG-1639, BUG-1640, BUG-1602
---

## Report
1. **Superweapons `0..11` (`0x00BF8BB0` -> `0x00BE5D30`) gaps:**
   - `h_LaunchGlobalSW` (`civ_rivals.cpp:1689, 3363`) only hooks SW 2 (`0x00BE4300` Military ICBM), not SW 5 (`0x00BDC4A0` Religious Fanatical Frenzy) or SW 8 (`0x00BE4550` Economic Global Merger), leaving NPC-launched SW 5/8 unblocked at launch in Rivals.
   - **Visual FX are never synced to Guests for ANY of the 12 superweapons:** `civ_shots.cpp:229-250` (`fire_observed`) only observes `cToolManager::FireTool` calls where `owner` is a tracked vehicle or turret (`0x0436F342`), ignoring `cCity` (`city+0x34`) and Swarm effects (`0xB332DE96`, `0xBBC37988`). Guests never see beams, bombs, blasts, or holograms.
   - Gadget Bomb (SW 1) and ICBM (SW 2) emit planet-wide hostility `ApplyRelationship(..., 0x05776D99, 1.0)`, which is not listed in `is_native_civ_war_event` (`civ_rivals_logic.h:1165`).
2. **City Planner ornaments (`0x4D863C8B` -> `0x00BE1FD0`), city wall style (`0x2B885DF4` -> `0x00BE7090`), and anthem composer (`0x44EF2B8` -> `0x00E9FFF0`/`0x00EA0E80`):** Completely unhooked; `PlannerSnap` only diffs buildings and turrets.

## Root cause
- `civ_rivals.cpp:1689` hooks only `0x00BE4300`.
- `civ_shots.cpp:229-250` filters out `cCity` owners.
- `civ_rivals_logic.h:1165` omits `0x05776D99`.
- `PlannerSnap` (`civ.cpp:926-1132`) omits ornaments (`+0x308`), city wall styles, and anthem changes.

## Fix
Pending.

## Verification
Pending.

## History
- 2026-12-09: opened from Pass 3 exhaustive unhooked-actions census.
