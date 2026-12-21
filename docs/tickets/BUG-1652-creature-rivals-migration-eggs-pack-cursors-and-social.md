---
id: BUG-1652
title: "Creature: Rivals guest nest migration, egg protection, enemy pack friendly cursors, Summon Flock pack loss, and concurrent social softlock"
status: fixed
kind: desync
stage: Creature
reported: 2026-12-09
source: Pass 1 & Pass 2 forensic audit of creature_rivals.cpp, nest.cpp, player_rules.cpp, npc.cpp, drama.cpp, social.cpp
role: both
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: 87a24c3f, 9331a44f
tests: creature, guest_befriend_creature, rivals_creature, tests/creature_rivals_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-1624, BUG-1650
---

## Report
Several Creature Stage (Rivals and Together) state sync and cursor/AI asymmetries between Host and Guests:
1. **Guest nest migration never syncs to Host or Guest 2:** Host migration broadcasts via `kSkAssign`, but Guest 1 migration only updates local `g_nests[me]`; Host and Guest 2 keep Guest 1's old nest on the minimap and R7 protection/family spawns on the old nest.
2. **Host can eat Neutral/Allied Guest's home nest eggs:** Guests are blocked by `nest::on_eat`, whereas Host eats eggs natively (`cEgg::SetState(4)`) with no hook or cursor block.
3. **War enemy pack members appear as friendly allies:** On Guests, `player_rules.cpp::h_Friendly` (`line 372`) forces `CreatureFriendly == true` for every `NF_PACK` proxy (including War enemies' packmates); on Host, Guest's wild/Rogue pack recruits live in Host's native `cPosseSimulator` and appear as Host's own allies (`creature_player_owner` / `h_CursorKind` do not check `pack_owner_of`).
4. **Host home family passive vs Guest home family (`npc.cpp:1264, 1317`):** Guest home families proactively defend against approaching War rivals within 45 m; Host's home family ignores approaching War Guests until attacked. Also in Neutral + Friendly Fire, Guest 1's home family retaliates against Host (`has_stim_from(c, av)`) but not against Guest 2.
5. **Guest Summon Flock (`0x33`) stripped from pack in Rivals (`drama.cpp:424`):** Host's flock joins Host's pack, while Guest's flock has `a_PosseRemove` called without registering in `npc::g_pack_owners`.
6. **Creature Rivals draft baseline omits Guest 2/3 parts when Guest 1 wins (`creature_rivals.cpp:2335-2360`).**
7. **Concurrent socializing on same NPC (`social.cpp:1038, 1406-1488, 1989-2019`):** Two players socializing on the same NPC fight over animations/prompts, and when the first finishes (`done_already == true`), Host erases the second Guest's `g_games` entry without sending `K_RESULT`, leaving their social meter stuck open for 60 s.

## Root cause
- `mods/coop/creature_rivals.cpp:692-706, 1472-1486, 2127-2165, 2335-2360`, `nest.cpp:593-610`, `player_rules.cpp:369-377`, `npc.cpp:1262-1335, 2705, 5165`, `drama.cpp:424`, `social.cpp:1440-1448, 1998-2018`.

## Fix
- Added Guest nest migration sync over `kSkNestMigrate = 18` (`mods/coop/creature_rivals_logic.h`, `mods/coop/creature_rivals.cpp`) so Host updates nest ownership/R7/species and broadcasts `kSkAssign` to all Guests, and included Guest 2/3 parts in the draft baseline in `on_stage_race_end()`.
- Hooked `cEgg::SetState` (`h_SetState`) in `mods/coop/nest.cpp` to block Host eating Neutral/Allied Guest home-nest eggs in Creature Rivals.
- Checked `npc::pack_owner_of_creature()` in `player_rules.cpp` (`h_Friendly`), `creature_rivals.cpp` (`creature_player_owner()`, `h_CursorKind`), kept rival Guest Summon Flock members in Guest's isolated pack (`drama.cpp`, `npc.cpp`), and added Host/Guest home-family proactive War defense and Neutral+FF retaliation (`npc.cpp`, `ai_target()`).
- Rejected concurrent social engages on an already-engaged NPC and always sent `K_RESULT` (closing meter immediately on cancel/fail) in `mods/coop/social.cpp` (`host_engage()`, `host_prompt_tick()`, `on_message()`).
- Verification scope: New C++ unit assertions in `tests/creature_rivals_tests.cpp` (`87a24c3f`) + `make test` + broad live SPORE-lab PASS (`out/lab/20261209-143934` `creature`; `144554` `guest_befriend_creature`, `rivals_creature`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-143934 (creature), out/lab/20261209-144554 (guest_befriend_creature, rivals_creature).

## History
- 2026-12-09: opened from Pass 1 and Pass 2 forensic Creature audits.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
