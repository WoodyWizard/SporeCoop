---
id: BUG-1685
title: "Cell & Creature KO/GA: killer triggers instant proximity auto-revive, Mating/Editor/abilities usable while Knocked Out, and puppets/stun missing kScenario/kTribe gates"
status: fixed
kind: bug
stage: Cell
reported: 2026-12-09
source: YouTube VOD (-xqGYWL9n-Q 01:05:38, 01:08:26, 01:09:25) + Cluster C & VOD Cluster 1 audit
role: both
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: f5fb69af, 385318f7, 9331a44f, bcf3f675, f9f4b22c
tests: cell_coop, creature, rivals_cell, tests/cell_tests.cpp, tests/revive_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-1630, BUG-1631, BUG-1632, BUG-1653
---

## Report
1. **Killing a player in FF/Rivals melee immediately auto-revives them ("нокаутирован и возрождён одновременно", `01:05:38`, `01:09:25`):** `cellsync.cpp:715` (`downed_tick`) and `revive.cpp` pick `nearest_partner(..., true)` without excluding hostile/War players or a player who just inflicted FF damage.
2. **Mating Call, Editor, abilities, and stage-advance remain usable while Knocked Out ("Размножение без сознания", `01:08:26`):**
   - In Cell (`cellsync.cpp` / `cellsync_combat.cpp`): while `g_downed == true`, Mating Call (`0x00E760F0`), mate contact (`0x00E78D10`), Cell Editor entry (which clears `g_downed` for a free self-revive!), passive contact damage, and Creature stage-advance are NOT blocked.
   - In Creature (`revive.cpp`): while `revive::down() == true`, Mating Call, Creature Editor entry, social abilities (`social.cpp:1387`), combat abilities/throw/pickup/eat, and Tribe stage-advance are NOT blocked.
3. **Stage-gate omissions (`puppets.cpp:302`, `player_rules.cpp:109, 1099, 1114, 1137`):** `partner_pass_tick()` excludes `modes::kScenario` (causing Captain bodyblocking and green social hover ring in GA Play Mode), and `h_Stun` / `K_STUN_PLAYER` / `K_STUN_PROXY` are hard-gated to `in_creature_stage()`, dropping enemy/Host stuns in GA and NPC stun stars in Tribe.

## Root cause
- Missing hostile/FF-attacker exclusion in proximity revive, missing `g_downed` / `revive::down()` gates on mating/editor/abilities/evolve, and missing `kScenario` / `kTribe` stage checks.

## Fix
- Excluded War enemies and recent FF/PvP attackers from proximity auto-revive in Cell (`can_partner_revive()`, `g_recent_ff_attacker`, `note_ff_attacker()` in `mods/coop/cell_logic.h`, `cellsync.cpp`, `cellsync_combat.cpp`, `f5fb69af`) and Creature (`helper_allowed()`, `kHostileBlockS = 15.0`, `revive::note_pvp_damage()` in `mods/coop/revive_logic.h`, `revive.cpp`, `npc.cpp`, `385318f7`).
- Blocked Mating Call, mate contact, Editor entry, stage advance, `ExecuteInteraction` (non-push/non-incoming-poison), abilities, pickup/throw, egg eating, and social actions while Knocked Out in `cellsync.cpp` (`h_CellMatingCall`, `h_CellMateMeeting`, `h_CellOpenEditor`, `h_CellEndTrigger`), `cellsync_combat.cpp` (`ko_blocks_exec_inter()`), `vote.cpp` (`h_Submit`, `h_CellToCreature`, `h_CellStageEnd`, `bcf3f675`), `player_rules.cpp`, `nest.cpp`, `guest_mating.cpp`, and `social.cpp`.
- Extended `partner_pass_tick()` (`mods/coop/puppets.cpp`) to `modes::kScenario` and `stun_stage_ok()` (`mods/coop/player_rules.cpp`) to `kScenario` and `kTribe` (`385318f7`).
- Switch: `cell.ko_revive_filter` (`mods/coop/cellsync.cpp`, default on).
- Verification scope: New C++ unit tests in `tests/cell_tests.cpp` (`f5fb69af`) and `tests/revive_tests.cpp` (`87a24c3f`) + `make test` + broad live SPORE-lab PASS (`out/lab/20261209-143934` `creature`; `144554` `cell_coop`; `150122` `rivals_cell`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-143934 (creature), out/lab/20261209-144554 (cell_coop), out/lab/20261209-150122 (rivals_cell).

## History
- 2026-12-09: opened from YouTube VOD `-xqGYWL9n-Q` and Cluster C / VOD Cluster 1 audits.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
