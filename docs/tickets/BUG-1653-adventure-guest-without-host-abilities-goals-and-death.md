---
id: BUG-1653
title: "Galactic Adventures: Guest-to-Guest runs and Adventure Editor fail without Host, plus guest captain abilities, concurrent goals, objects, and death"
status: fixed
kind: bug
stage: Adventure
reported: 2026-12-09
source: Pass 1 & Pass 2 forensic audit of mods/coop/adventure.cpp, adventure_logic.h, adv_editor.cpp, player_rules.cpp
role: guest
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: d2fdb736, ad3dea7d, f286d85f, f0db6072
tests: tests/adventure_tests.cpp, tests/adv_editor_tests.cpp, tools/ga_lab.py
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-1474, BUG-1670, BUG-1671
---

## Report
1. **Guest 1 <-> Guest 2 adventure runs fail completely when Host is outside the adventure:** Even though Space Stage shares adventure missions (`K_ADV_MISSION`), if Guest 1 and Guest 2 beam down into the same adventure (or Quick Play) without Host, they get no Quick Play invite (`K_HOST_ADV`), no shared goals, no act transitions, no shared outcome, no building deaths, and no synchronized NPC/enemy actors or animations.
2. **Shared Adventure Editor fails for Guest 1 <-> Guest 2 when Host is not in Edit mode:** `adv_editor.cpp` drops all messages when Host is outside edit mode.
3. **Guest limitations even when Host IS in the adventure:**
   - **Non-damage captain abilities (Stun, Knockback, Charm, Fear, Ally Heal)** work on Host but are dead for Guests (`damage_filter` only forwards `damage > 0.f`, and `player_rules.cpp` hooks require `kCreature`).
   - **Concurrent multi-count goals and same-`obj_id` building deaths** drop the second player's progress because Guests send absolute `cur_count + 1` instead of deltas (`commit_goal`: `g.count <= prev`, `commit_death`: `deaths <= prev`).
   - **Partial building/turret damage** is unsynced (only `kBuildingNoun` `0x070703B3` `hp <= 0` deaths sync via `K_DEATH`; Pass 3 verified crates/barrels/mines/grenades have nouns `0x018C88E4`/`0x03A2511E` and do NOT sync even on death, tracked in `BUG-1670`).
   - **Captain held items, Guest -> Host NPC/vehicle/building item transfers, gates, and vehicles** are unsynced.
   - **Guest out-of-lives death (`SetState(6)`):** Held silently so the run continues, but with no respawn/revive path in `kScenario`, leaving the Guest stranded dead until Host wins or fails.

## Root cause
- `mods/coop/adventure.cpp:848-866, 951-989, 1032-1111, 1427, 1548-1558, 1634-1939, 1994-2040`, `adventure_logic.h:259-282, 323-338`, `adv_editor.cpp:1427-1641`, `player_rules.cpp:109, 282, 423, 677, 797`, `revive.cpp:83`.

## Fix
Pending.

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/ga-lab/20261209-150131 (s2_crystal_mine_combat, s5_editor_create_and_play), out/ga-lab/20261209-150826 (s1_quickplay_join, s3_mr_puzzle_gates).

## History
- 2026-12-09: opened from Pass 1 and Pass 2 forensic Galactic Adventures audits.
