---
id: BUG-1680
title: "Rivals/Together cross-leaks: sticky spaceext::g_rivals breaks 5 non-Space Together systems, party_difficulty nerfs Civ Rivals PvP, Governor roles/give/own_progress leak, and Roar fears Host pack"
status: open
kind: bug
stage: All
reported: 2026-12-09
source: Cluster C expansion audit of rivals.cpp, space_rivalry.cpp, party_difficulty.cpp, civ.cpp, drama.cpp, own_progress.cpp, player_rules.cpp
role: both
versions: 0.8.6
fixed_in:
branch:
commits:
tests:
switch:
signature:
docs:
related: BUG-1558, BUG-1566, BUG-1573, BUG-1579, BUG-1623, BUG-1625
---

## Report
Seven verified Rivals <-> Together cross-contamination bugs across all stages:
1. **Sticky `spaceext::g_rivals` breaks 5 non-Space Together subsystems (`rivals.cpp:629`, `space_rivalry.cpp:1080, 1100`):** After visiting Space Rivals, loading a Cell/Creature/Tribe/Civ Together world leaves `spaceext::rivals() == true`, breaking Civ Together design sync (`designs.cpp:102, 655`), forcing Cell Together PvP ON (`cellsync_combat.cpp:205`), disabling Creature pass-through (`puppets.cpp:302`), disabling Host pause wait (`host_busy.cpp:269`), and hiding partner arrows (`coop.cpp:3077`). Also `g_kept_rivals` forces Space Rivals back on across sessions even after switching preset to Together.
2. **`all.party_difficulty` leaks into Rivals and nerfs Civ Rivals PvP building damage (`party_difficulty.cpp:28`, `civ.cpp:2174`, `settings_core.h:458-492`).**
3. **Together Civ Governor roles (+25% Military / 2x-3x Economic) and F9 role selector leak into Civ Rivals (`civ.cpp:2048, 2168`, `civ_host.cpp:404`, `civ_shots.cpp:771`, `coop_ui.cpp:1344, 1994`).**
4. **Creature Rivals Guests permanently blocked from rain storms & meteor strikes (`drama.cpp:226-232`).**
5. **Together-only `own_progress` banners, level cap & stage-end hold missing `!cellsync::rivals_active()` (`own_progress.cpp:603, 685, 693`).**
6. **`tribe::give_selected()` (`tribe.cpp:6485`) & `civ::give_selected()` (`civ.cpp:4569`) still transfer units/cities across rival factions (`BUG-1573` was UI-only).**
7. **Dual-flag Space Rivals mismatch (`shared.cpp:279` vs `space_finale.cpp:320, 451, 477`), Together toast in Civ Rivals (`civ_editors.cpp:453`), and Guest Raging Roar (`0x31`) fearing Host's home nestmates & shared pack in Together `own` mode (`player_rules.cpp:453-478`).**

## Root cause
- Missing stage scoping on `spaceext::rivals()`, missing `!rivals::active_in_stage()` guards on Together features, and `roar_one` checking only exact species equality.

## Fix
Pending.

## Verification
Pending.

## History
- 2026-12-09: opened from Cluster C Rivals/Together cross-contamination audit.
