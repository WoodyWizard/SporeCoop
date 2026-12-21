---
id: BUG-1677
title: "Tribe Rivals: BT_AttackStructure cancels Guest Action 15 on neutral huts (0x00DBAB8F), disables combat sprint, +0x550 auto-swaps tools (0x00DA9450), and realign credits wrong conqueror"
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-09
source: Cluster B & C audit of SporeApp.exe (0x00DBAAF0, 0x00DB7120, 0x00DBD460, 0x00DA9450), realign.cpp:317, wsync.cpp:1064
role: guest
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: 5f9bef23, ce416638, 81bb5617, 67b50d7e
tests: rivals_tribe, rivals_tribe_abilities_pets, rivals_tribe_pop_cap, tests/tribe_rivals_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-1580, BUG-1585, BUG-1620, BUG-1643, BUG-1660
---

## Report
Four verified Tribe Rivals ownership asymmetries uncovered across `SporeApp.exe`, `realign.cpp`, and `wsync.cpp`:
1. **`BT_AttackStructure` (`FUN_00DBAAF0` @ `0x00DBAB8F..0x00DBABE9`) immediately cancels Guest `Action 15` (Attack Hut/Tool) on Neutral/Friendly NPC villages:** Because `!IsPlayerOwned()`, Spore checks `GetRelationshipLevel >= 2` and calls `Citizen_CancelAction(citizen, 15)`. Sibling `BT_Combat` (`0x00DB7A5E`) disables combat sprint (`Creature_SetSprint`) for Guests, and `BT_Harvest` (`0x00DBDA07`) skips wild egg theft anger.
2. **Autonomous NPC tool-dropping (`FUN_00DA9450` @ `0x00DA94BD`, sibling of `BUG-1620`):** Guest's taken-over tribe keeps `cTribe+0x550 (mTribeArchetype) != 0`, so whenever Guest citizens are briefly idle, Host's BT sends them to drop manually-assigned weapons/instruments and grab old NPC archetype tools.
3. **`realign.cpp:317-335` falsely credits Guest 1 with Host/Guest 2's NPC village conquests + one-way `0 -> 1` hut defeat:** `conquer_village` -> `fell_hut_by(hut, -1)` (`tribe.cpp:3606`) falls back to swapped `player_tribe()` (Guest 1's own tribe!) as attacker, triggering local conquest credit on Guest 1. Also `realign.cpp` never reverts `1 -> 0` if Host reloads an earlier save, and `realign.cpp:126` tags `kFlPlayer` via swapped `player_tribe()`.
4. **`wsync.cpp:1064-1097` (`r_tcolor`/`s_tcolor`) uses `npc_tribes()` in Tribe Rivals**, omitting Host's and Guest's own tribe color sync.

## Root cause
- `cons_spoof_tribe_for_citizen()` (`tribe.cpp:601`) only spoofs `Action 22`; `FUN_00DA9450` is unhooked; `tribe.cpp:3606` uses swapped `player_tribe()`; `wsync.cpp:1064` omits Rivals `all_tribes_ref()`.

## Fix
- Extended `should_spoof_rivals_citizen_bt()` (`mods/coop/tribe_logic.h`) and `h_BTTick` / `h_TribeIsPlayerOwned` / `h_ToolIsPlayerOwned` / `h_FoodMatIsPlayerOwned` (`mods/coop/tribe.cpp`) to spoof `IsPlayerOwned` during `Action 15` (`BT_AttackStructure`), `BT_Combat` (`0x05218BB3u`), `BT_Harvest`, and `BT_GiftFood` (while never spoofing chieftain knockout `0x05CA7FA7u`); shared `tribe::spoofed_player_pol_id()` with `civ_rivals.cpp`'s single hook on `0x00B1F910` (`67b50d7e`).
- Hooked `SporeCoop::BT_NpcAutoGrabTool` (`0x00DA9450`, `h_BTNpcAutoGrabTool`) in `mods/coop/tribe.cpp` to prevent autonomous NPC archetype tool-swapping on Guest rival citizens.
- Fixed `mods/coop/realign.cpp` (`collect()`, `compare()`, `decide_hut_realign()`) and `mods/coop/tribe.cpp` (`fell_hut_by()`) to use a neutral attacker (`nullptr`) on negative owner fallback, tag `kFlPlayer` via unswapped tribe, and support `1 -> 0` hut revert (`HutRealignAction::RevertUp`) on Host save reload; included Host's tribe in `wsync.cpp` `r_tcolor`/`s_tcolor` (`83de8e81`).
- Verification scope: New C++ unit test `v087_tribe_wave1_logic()` in `tests/tribe_tests.cpp` (`ce416638`: BT spoof matrix & hut realign 0->1 / 1->0) + `make test` + broad live SPORE-lab PASS (`out/lab/20261209-144554` `rivals_tribe`, `rivals_tribe_pop_cap`; `145728` `rivals_tribe_abilities_pets`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-144554 (rivals_tribe, rivals_tribe_pop_cap), out/lab/20261209-145728 (rivals_tribe_abilities_pets).

## History
- 2026-12-09: opened from Cluster B and C Tribe Rivals expansion audits.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
