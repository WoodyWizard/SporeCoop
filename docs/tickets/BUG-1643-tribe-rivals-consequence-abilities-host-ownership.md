---
id: BUG-1643
title: "Tribe Rivals: consequence abilities (Traps 52, Fire Bombs 55, Fireworks 56, Beastmaster 57) hardcode Host ownership"
status: open
kind: bug
stage: Tribe
reported: 2026-12-09
source: Pass 2 forensic audit of Tribe consequence abilities in SporeApp.exe and mods/coop/tribe.cpp
role: both
versions: 0.8.6
fixed_in:
branch:
commits:
tests:
switch:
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
Pending.

## Verification
Pending.

## History
- 2026-12-09: opened from Pass 2 forensic Tribe audit.
