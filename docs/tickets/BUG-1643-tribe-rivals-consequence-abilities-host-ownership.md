---
id: BUG-1643
title: "Tribe Rivals: consequence abilities (Traps 52, Fire Bombs 55, Fireworks 56, Beastmaster 57) hardcode Host ownership"
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-09
source: Pass 2 forensic audit of Tribe consequence abilities in SporeApp.exe and mods/coop/tribe.cpp
role: both
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: 5f9bef23, ce416638, 81bb5617, b2d3e9d0
tests: rivals_tribe, rivals_tribe_abilities_pets, tests/tribe_tests.cpp, tests/tribe_rivals_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-1564
---

## Report
Tribe consequence abilities work properly for Host, but break severely for Guests in Tribe Rivals (and partially in Tribe Together):
1. **Fire Bombs (`55`, `SuperPower_Aggressive`):** In Tribe Rivals at War, Guest -> Host Fire Bombs deal **0 damage** to Host's citizens, main hut, and tool huts; Guest 1 -> Guest 2 Fire Bombs blast **Guest 1's own tool huts**.
2. **Fireworks (`56`, `SuperPower_Social`):** Guest 1's Fireworks credit **Host** with the `+Friendly` boost (`0x0530CF07`) and ceasefire truce while NPCs remain hostile to Guest 1; near Guest 2, it mutates Guest 2 <-> Host relations.
3. **Traps (`52`, `SuperPower_Carnivore`):** Traps (`0x061494BE`) are invisible to Guests, and trap damage is always attributed to Host's chieftain and political ID (`ao = 0`). If Guest 1 is at War with Guest 2 while Host is Neutral with Guest 2, Guest 1's traps deal 0 damage to Guest 2; if Host is at War with Guest 1, Guest 1's own traps kill Guest 1's own citizens.
4. **Beastmaster (`57`, `SuperPower_Versatile`):** Shares a single global summon vector `[TribeUI + 0x94]` on Host, so one player's summons consume everyone else's summon cap.
5. **Together & Guest cooldown HUD:** In Together mode, `host_consequence_ability` (`tribe.cpp:4462, 4481`) runs Guest's ability on Host's chieftain (hijacking Host's chieftain and cooldown). In all modes, Guest's local cooldown HUD resets after a hardcoded `2.0 s` (`tribe.cpp:4442`) instead of syncing the real Host recharge time.

## Root cause
Verified in `SporeApp.exe` disassembly:
- `BT_FireBombs` (`0x00DB44E0..0x00DB4537`) skips `target->spatial->IsPlayerOwned() == true`. `mods/coop/tribe.cpp:575-580` (`h_TribeIsPlayerOwned`) returns `true` for `g_spoof_player_tribe` and then falls through to `o_TribeIsPlayerOwned` (which still returns `true` for Host!), while `cTribeTool::IsPlayerOwned` (`0x00C9DB50`) and `cFoodMat::IsPlayerOwned` (`0x00C9BEC0`) call `GetPlayerTribe()` directly and `decide_damage(ao == vo)` (`tribe_rivals_logic.h:529`) returns `Passthrough`.
- `BT_FireworksReaction` (`0x00DAEA55..0x00DAEC24`) hardcodes `GetPlayerPoliticalID()` (`0x00DAEA86`) and `GetPlayerTribe()` (`0x00DAEB44`).
- Trap trigger (`0x00BCC0A7..0x00BCC11A`) hardcodes `GetPlayerTribe()->GetChieftain()` and `GetPlayerPoliticalID()`, and `0x061494BE` is not synced in `worldobj.cpp`.

## Fix
- Hooked `SporeCoop::Tribe_IsPlayerOwned`, `cTribeTool_IsPlayerOwned` (`0x00C9DB50`), `cFoodMat_IsPlayerOwned` (`0x00C9BEC0`), `GetPlayerTribe`, and `GetPlayerPoliticalID` in `mods/coop/tribe.cpp` so Fire Bombs (`55`) and other Rivals abilities respect the acting Guest's tribe instead of Host.
- Hooked `SporeCoop::BT_FireworksReaction` (`0x00DAE910`), `BT_Beastmaster` (`0x00DB9310`), `cTribeTrap_Create` (`0x00DAED00`, fixed to `thiscall(nounMgr)` in `b2d3e9d0`), and `cTribeTrap_Trigger` (`0x00BCBDF0`) in `mods/coop/tribe.cpp`: spoofed acting tribe for Fireworks and Trap damage, synced visual trap proxies over `kAnimTribeTraps = 26`, and isolated per-player Beastmaster summon vectors (`g_beastmaster[8]`).
- Updated `host_consequence_ability()` in `mods/coop/tribe.cpp` so Together-mode Guest casts do not hijack Host's chieftain/cooldown, and synced real native recharge timers to Guest HUD over `kAnimTribeCombat = 25` (`host_send_combat_and_cd()`).
- Verification scope: New C++ unit test `v087_tribe_wave1_logic()` in `tests/tribe_tests.cpp` (`ce416638`) + `make test` + broad live SPORE-lab PASS (`out/lab/20261209-144554` `rivals_tribe`; `145728` `rivals_tribe_abilities_pets`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-144554 (rivals_tribe), out/lab/20261209-145728 (rivals_tribe_abilities_pets).

## History
- 2026-12-09: opened from Pass 2 forensic Tribe audit.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
