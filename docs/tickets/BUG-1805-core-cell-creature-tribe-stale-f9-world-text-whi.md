---
id: BUG-1805
title: "Core/Cell/Creature/Tribe: stale F9 world text while closed, frame-1 ImportPNG warning, Cell sync-check kRes/TTL gap, and Creature/Tribe diagnostic noise"
status: fixed
kind: bug
stage: All
reported: 2026-12-11
source: Overnight v0.8.8 DeepSeek playtest marathon (01/02/03/04/05/07)
role: both
versions: 0.8.8
fixed_in: 0.8.8.1
branch: main
commits: 2f5f784b
tests: make test, cell_coop, cell_sync_check, rivals_cell, creature, rivals_creature, ui
switch: none (multi-module UI/startup/sync-check/log polish verified by live lab 20261211-112832 and make test)
signature:
docs:
related: BUG-0636, BUG-1625, BUG-0381
---

## Report
Minor functional and diagnostic defects observed across the v0.8.8 overnight marathon:
1. `07-civ-together` (`PLAYTEST-003`): `coop_ui::debug_state()` reported stale vote banner text in `world` while the F9 window was closed.
2. All runs: `creations_library` queued `ImportPNG` on frame 1 before `App::cSporeApp::Init` completed (`mode_id() == 0`), logging bogus `ImportPNG failed` `[WRN]` noise and delaying import 60 s.
3. `01-cell-rivals` / `02-cell-together`: transient 1-object Cell `sync-check` mismatch (`c: 1 missing on the guest`).
4. `03-creature-together` / `04-creature-rivals`: spurious `[WRN]` on live unherded wild NPCs parked at `(0,0,0)` for 1 recycling tick and on far-away fruit `carry_rx` pickups; `05-tribe-together`: ambiguous `at 0.0 m` log wording for spawned NPC tribes.

## Root cause
1. `mods/coop/coop_ui.cpp` `refresh()` returned early when `!g_want_open`, leaving stale text in `D.world` that `debug_state()` printed.
2. `mods/coop/creations_library.cpp` scheduled `import_one_task` without checking `cur_mode != 0`.
3. `mods/coop/cellsync.cpp` `sync_entries()` lacked the `F<void*>(c, kRes)` and `pose_finite()` filters used by `cellsync_host.cpp`, and `g_eaten` TTL (`5.0` s) exceeded `diag_sync.cpp`'s `3.0` s recheck window.
4. `mods/coop/npc.cpp` warned on `!hn.dead` even when `herd == nullptr` and not in pack; `mods/coop/player_rules.cpp` logged `SK_WARN` for fruit/far pickups without a local copy; `mods/coop/tribe.cpp` printed `at %.1f m` instead of `(%.1f m from host)`.

## Fix
1. `mods/coop/coop_ui.cpp`: read live `A.world_line()` in `debug_state()` when `!g_want_open`.
2. `mods/coop/creations_library.cpp`: gate `import_one_task` queueing on `cur_mode != 0`.
3. `mods/coop/cellsync.cpp`: add `!F<void*>(c, kRes)` and `pose_finite()` guards to `sync_entries()` and tighten `g_eaten` TTL from `5.0` s to `2.5` s.
4. `mods/coop/npc.cpp`: warn on `(0,0,0)` NPCs only when `hd || in_pack`; `mods/coop/player_rules.cpp`: downgrade fruit or `> 40 m` `carry_rx` no-copy logs to `SK_INFO`; `mods/coop/tribe.cpp`: clarify log text to `(%.1f m from host)`.

## Verification
- FAIL run: overnight v0.8.8 playtest `out/ai-playtest/overnight-0.8.8-20261211-025418` (`01/02/03/04/05/07`: frame-1 `ImportPNG failed`, Cell 1-object mismatch, stale closed F9 `world`, Creature/Tribe log noise).
- PASS run: `make test` (10/10 PASS) and live `SPORE-lab` run `20261211-112832` (`cell_coop`, `cell_sync_check` 731 objects OK, `rivals_cell`, `creature`, `rivals_creature`, `ui` all PASS, 0 `ImportPNG failed` across all 30 live logs).

## History
- 2026-12-11: Filed from forensic audit of v0.8.8 overnight marathon.
- 2026-12-11: Fixed in `2f5f784b`, verified in `make test` and live lab `20261211-112832`.
