---
id: BUG-1675
title: "Save-Strip: mid-COMSerializer double save_start/save_end, Space mirror planet save leak, Rivals herd/species/draft leaks, and save-hook ordering"
status: fixed
kind: bug
stage: All
reported: 2026-12-09
source: Cluster A & B expansion audit of save-stripping tickets (BUG-0255, BUG-0426, BUG-1315, BUG-1475, BUG-1522, BUG-1579, BUG-1625)
role: both
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: 40ce8d97, 1c3a1842, d6efb74c, 83de8e81, f9f4b22c
tests: save_hygiene, rivals_tribe, rivals_civ, rivals_space
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-0255, BUG-0426, BUG-1315, BUG-1475, BUG-1522, BUG-1579, BUG-1625
---

## Report
Six unfixed save-stripping hazards uncovered across `savestrip.cpp` and stage modules:
1. **Double `save_start -> save_end -> save_start` mid-`COMSerializer::Write` (`mods/coop/savestrip.cpp:263-282, 433-435`):** `world_save(true)` runs `start_hooks()`, then the first `h_Write` sees `fresh == true` and invokes `start_hooks()` again while `!g_hooks_ended`, executing every module's `save_end()` and `save_start()` (including `SetPlayerTribe` + `rebuild_minimap()`) in the middle of serialization!
2. **Mirror planet save leak & fragile global `SaveGame` hook (`mods/coop/space_allies.cpp:1223-1284, 2890-2904`):** Saving while landed on a partner's mirror planet writes the synthetic mirror `cEmpire`, star ownership, and `cPlanetRecord` colony mutations into the `.spo` save; additionally the global `SaveGame` hook for ALL stages is gated on 36 Space symbols.
3. **Guest Creature Rivals herd & species mutations never stripped (`mods/coop/creature_rivals.cpp:1909`):** `save_start()` returns early when `!is_host()`, leaking mutated herd scale, evolution flags, and species profiles into Guest saves.
4. **Host Civ Rivals nation species (`+0x268`) and drafted designs (`a_CivSetDesign`) not restored on save (`mods/coop/civ_rivals.cpp:1786, 3088, 3166` vs `802-852`).**
5. **Pre-restore save-hook ordering leaks temporary `0x7D......` keys (`mods/coop/civ_species.cpp:95, 272`, `mods/coop/tribe_species.cpp:128, 320, 341`):** Registered before `civ_rivals`/`tribe_rivals`, so they read swapped Guest `player_civ()`/`player_tribe()` (`BUG-1625` #4 only fixed `tribe.cpp:3022`).
6. **Fallback puppets in `avatar_herd` bypass `creature_filter` (`mods/coop/savestrip.cpp:362-364`)** and leak into saves.

## Root cause
- Re-entrant `start_hooks()` inside `h_Write`, `SaveGame` hook hosted inside `space_allies.cpp`, Host-only guard in `creature_rivals::save_start`, and save-hook ordering relative to perspective swap.

## Fix
- Guarded `h_Write` against mid-`COMSerializer` double `start_hooks()` via `g_world_save_hooks_ran`, moved the global `cGamePersistenceManager_SaveGame` hook into `mods/coop/savestrip.cpp` / `savestrip.h` (`add_save_game_hooks()`), and added `avatar_herd_save_start`/`end` to strip fallback puppets cleanly around saves (`83de8e81`).
- Registered `space_allies.cpp` `save_game_before`/`save_game_after` via `savestrip::add_save_game_hooks()` and temporarily unapplied landed mirror planet mutations during synchronous `SaveGame` (`d6efb74c`, `83de8e81`).
- Enabled Creature Rivals herd/species save-stripping on Guests too (`mods/coop/creature_rivals.cpp`, `87a24c3f`), recorded and stripped Host/Guest Civ Rivals species (`+0x268`) and drafted designs (`mods/coop/civ_rivals.cpp`, `1c3a1842`), and read original unswapped player tribe/civ in `mods/coop/tribe_species.cpp` (`real_player_tribe()`, `40ce8d97`) and `mods/coop/civ_species.cpp` (`1c3a1842`).
- Switch: `allies.mirror_save_strip` (`mods/coop/space_allies.cpp`, default on).
- Verification scope: `make test` + live SPORE-lab PASS (`out/lab/20261209-144554` `save_hygiene`, `rivals_tribe`; `145728` `rivals_civ`, `rivals_space`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-144554 (save_hygiene, rivals_tribe), out/lab/20261209-145728 (rivals_civ, rivals_space).

## History
- 2026-12-09: opened from Cluster A and B save-stripping expansion audits.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
