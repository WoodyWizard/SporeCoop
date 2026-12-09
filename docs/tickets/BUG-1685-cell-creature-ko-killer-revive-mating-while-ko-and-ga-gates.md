---
id: BUG-1685
title: "Cell & Creature KO/GA: killer triggers instant proximity auto-revive, Mating/Editor/abilities usable while Knocked Out, and puppets/stun missing kScenario/kTribe gates"
status: open
kind: bug
stage: Cell
reported: 2026-12-09
source: YouTube VOD (-xqGYWL9n-Q 01:05:38, 01:08:26, 01:09:25) + Cluster C & VOD Cluster 1 audit
role: both
versions: 0.8.6
fixed_in:
branch:
commits:
tests:
switch:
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
Pending.

## Verification
Pending.

## History
- 2026-12-09: opened from YouTube VOD `-xqGYWL9n-Q` and Cluster C / VOD Cluster 1 audits.
