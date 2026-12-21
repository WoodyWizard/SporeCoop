---
id: BUG-1687
title: "Creature Rivals: blank Cell card/Omnivore overwrite, 30-50 HP Guest spawn, own nestmates Met-species cutscene & no defense, pack teleport to Host, Hunt 4/5 softlock, social walk-away, and Creature->Tribe editor crash"
status: fixed
kind: bug
stage: Creature
reported: 2026-12-09
source: YouTube VOD (-xqGYWL9n-Q 01:22:22-02:22:12) + history.cpp / creature_rivals.cpp / npc.cpp / social.cpp / world.cpp audit
role: guest
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: 87a24c3f, 9331a44f, bcf3f675, f9f4b22c
tests: creature, rivals_creature, dna_own, tests/creature_rivals_tests.cpp, tests/history_rivals_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-1650, BUG-1651, BUG-1652, BUG-1678
---

## Report
Seven verified Creature Stage Rivals bugs from YouTube VOD `-xqGYWL9n-Q`:
1. **Blank Cell consequence card & overwritten Omnivore diet on Guests (`01:22:22`, `01:26:12`):** `history.cpp:590-601` polls `own_cell_card()` only every 2 s while `mode == kCell`; fast transitions or `0` cause `record_of` (`209`) to initialize Guest from Host's `cPlayer` (`cards[0] == 0` or Host's card).
2. **Guests spawn in 30-50 HP high-tier zones (`01:22:32`, `01:36:18`, `03:58:18`):** `creature_rivals.cpp:1145-1160` checks `game::brain_level() == 0` of the **Host** (disabling starter-zone filtering if Host already leveled up or on `Far` distance), and unloaded distant herds (`mcnt == 0`) have `avg_max_hp == 0.0f`, bypassing the HP tier filter.
3. **Own nestmates trigger "Met another species" cutscene (`01:31:18`), spam greetings, and refuse to defend Guest from wild predators (`01:25:30`, `02:14:12`):** `swap_herd_species` (`creature_rivals.cpp:867-947`) never registers Guest's species in `mMetSpecies`, and `npc.cpp:1262-1290` only defends Guest against War-status rival players, never against wild predators attacking Guest at their own nest.
4. **Guest packmates teleport to Host, join Host's pack, and turn invisible (shadow only) (`01:39:37` - `01:57:37`):** When Guest enters Editor, dies, or goes far away, `npc.cpp:1240-1257` (`ai_target`) returns `nullptr`, letting Host's native `cPosseSimulator` pull and teleport Guest's packmates to Host's avatar.
5. **Hunt/Extinction counter stuck at `4/5` (`01:45:07` - `01:46:47`, frame `01:45:20`):** `creature_rivals.cpp:1674-1715` tracks kills separately per player, so if 1 of 5 nest creatures was killed by another player/pack/rock/predator, the empty nest leaves Guest stuck at `4/5` forever; even on `became_extinct`, rewards credit `player0` (Host).
6. **Wild NPCs walk away during Guest socializing (`01:33:46`, `01:53:31`):** `social.cpp:1450-1465` does not suppress `h_NPCTickAI` movement during an active Guest `g_games` session.
7. **Creature -> Tribe evolution while Guest is in Creature Editor causes Guest bounce-back, Host & Guest 2 freeze/crash (`not responding`), DNA/edit rollback, empty liminal world, and `Connection to host lost` (`02:15:36` - `02:22:12`):** `world.cpp:1993-2010, 3105-3111` defers `MSG_WORLD` for 2 s after editor exit while blocking synchronous slot load triggers UDP keepalive timeouts.

## Root cause
- See exact locations in `history.cpp:590`, `creature_rivals.cpp:867, 1145, 1674`, `npc.cpp:1240, 1262`, `social.cpp:1450`, `world.cpp:1993, 3105`.

## Fix
- Captured Guest `own_cell_card()` promptly in `kCell` and flushed immediately on `kCell` exit in `mods/coop/history.cpp` (`send_cell_card_if_changed()`, `83de8e81`).
- Estimated unloaded distant herd HP from `cHerd+0x154` / `cSpeciesProfile+0x56C` (`CreatureLevelHealth`), evaluated starter-zone protection from Guest's own `brain_level`, registered Guest home species in `cSpeciesRelationshipManager` (stopping "Met another species" cutscenes), and closed 4/5 empty-nest extinctions (`wild_species_nests_empty()`) crediting the killing Guest in `mods/coop/creature_rivals.cpp` (`87a24c3f`).
- Added Guest home-nestmate defense against wild predators (`mods/coop/creature_hp.cpp` `pack_defend()`, `385318f7`), anchored Guest packmates while Guest is in Editor/dead (`mods/coop/npc.cpp` `ai_target()`, `385318f7`), suppressed NPC walk-away during Guest social sessions (`mods/coop/social.cpp`, `87a24c3f`), and extended post-editor `deferred_tick()` settle window + UDP keepalive grace (`load_in_progress()`, `recent_share_out()`) for Creature -> Tribe evolution in `mods/coop/world.cpp` / `world.h` (`bcf3f675`).
- Verification scope: New C++ unit assertions in `tests/creature_rivals_tests.cpp` (`87a24c3f`) + `make test` + broad live SPORE-lab PASS (`out/lab/20261209-143934` `creature`; `144554` `rivals_creature`, `dna_own`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-143934 (creature), out/lab/20261209-144554 (rivals_creature, dna_own).

## History
- 2026-12-09: opened from YouTube VOD `-xqGYWL9n-Q` and Creature cluster audit.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
