---
id: BUG-1672
title: "Core & Global: live entity renames (City, Planet, Star, Civ, Empire, Adventure), City Wall/Anthem, console cheats, co-op badge progress, and direct LoadGame unhooked"
status: open
kind: desync
stage: All
reported: 2026-12-09
source: Pass 3 exhaustive unhooked-actions census of 0x00D0E170, 0x00B8E540, 0x00BBA620, 0x0067EF80, 0x00FE52C0, 0x00B271D0
role: both
versions: 0.8.6
fixed_in:
branch:
commits:
tests:
switch:
signature:
docs:
related: BUG-1654, BUG-1664, BUG-1670, BUG-1671
---

## Report
Cross-stage and global player actions verified unhooked in `SporeApp.exe`:
1. **Live entity renaming:** Renaming a City / Colony (`0x00D0E170` -> `UI::EditorNamePanel` on `cCity+0x34` in Civ City Planner and Space Colony Planner), Planet (`cPlanetRecord::SetName` `0x00B8E540`, `+0x18`), Star (`cStarRecord::SetName` `0x00BBA620`, `+0x60`), Civilization (`cCivilization::mName`), Empire (`cEmpire+0x3C`), or Adventure (`0x00EDB3C0`) stays 100% local. (Species/Creature, UFO, and Captain names already sync via `creations*.cpp`.)
2. **City Wall style (`0x00D130D0` `0x2B885DF4` -> `0x00BE7090`) and Anthem Composer (`0x44EF2B8` -> `0x00E9FFF0` / `0x00EA0E80` / `0x737D90F7`)** in Civ and Space Colony Planners: only the `BUG-1602` null-layout crash guard exists; style and anthem edits are 100% local.
3. **Console cheats (`Ctrl+Shift+C` -> `App::cCheatManager::ProcessLine` `0x0067EF80`):** Zero hooks, sync, or Guest guard. Guests can run `moreMoney` in Space, `spaceCreate`, `addDNA`, `refillMotives`, `unlockSuperWeapons`, or `rename star/planet` locally without Host policy/sync, and Host `setConsequenceTrait` does not propagate in `own` or Rivals modes.
4. **Co-op badge progress (`Simulator::cBadgeManager::AddToBadgeProgress` `0x00FE52C0`) & Guest badge persistence:** Partner co-op actions (kills, colonization, missions) do not credit the other player's badges, and `space_badges.cpp` keeps Guest badge snapshots only in Host RAM (lost on Host restart).
5. **Direct `LoadGame` (`0x00B271D0`) & Sporepedia local metadata/deletions:** `LoadGame` is only hooked when `coop.loadhook` debug switch is enabled, so reloading a save of the same stage without exiting to Menu relies on heuristics rather than an immediate epoch bump.

## Root cause
- No hooks exist on `cCity` / `cPlanetRecord` / `cStarRecord` / `cEmpire` name setters, `cCheatManager::ProcessLine` (`0x0067EF80`), `cBadgeManager::AddToBadgeProgress` (`0x00FE52C0`), `0x00EA0E80`, or release-mode `LoadGame` (`0x00B271D0`).

## Fix
Pending.

## Verification
Pending.

## History
- 2026-12-09: opened from Pass 3 exhaustive unhooked-actions census.
