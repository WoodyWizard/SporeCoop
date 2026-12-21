---
id: BUG-1660
title: "Tribe: domesticated pen egg collection (Action 13), wild species relations table, and Tribe Rivals Gift Food (Action 9)"
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-09
source: Pass 3 exhaustive unhooked-actions census of DoActionGeneric (0x00CD0C20), 0x00C90080, 0x00DB00C0, 0x00DBB7D0, social.cpp
role: guest
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: f6555875, 5f9bef23, ce416638, 81bb5617
tests: tribe_coop, rivals_tribe, rivals_tribe_abilities_pets, tests/tribe_tests.cpp, tests/tribe_rivals_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-1642, BUG-1644
---

## Report
Three Tribe Stage core interactions fail for Guests:
1. **Domesticated animal pen egg collection (`InputAction 0x23`, `CitizenAction 13 [0x0D]`):**
   - `ChooseInputActionID` (`0x00CCF130`) requires `*(float*)(tribe + 0x2C0) > 10.0f` on the egg basket ornament (`0x05B9A06E`). `0x00C90080` (called by `DomesticateAnimal` `0x00DB5E10`) creates the domesticated herd (`cTribe+0x19CC`), fence (`+0x19C4`), and basket (`+0x19C8`).
   - On Guests, `0x00C90080` never runs for in-session domestications (fence/basket never spawn), domesticated pets live in `npc.cpp` proxy herds rather than `cTribe+0x19CC`, and `cTribe+0x2C0` is never synced (stays `0.0f` forever). Guests always see an empty basket and can never trigger `0x23` to collect pen eggs.
2. **Wild species relation table (`cSpeciesRelationshipManager`) unsynced in Tribe Stage:**
   - `DoActionGeneric` (`0x00CD0C20` case `0x29`) checks `GetRelationship(animalSpecies) == 6` to pick Feed (`Action 20`, -5 food) vs Domesticate (`Action 25`).
   - `social.cpp:1609` and `1862` hard-gate `MSG_SPECIES` sync to `game::in_creature_stage() && game::avatar()`. Wild species befriended during Tribe Stage never reach `rel == 6` on Guests, trapping Guests in endless feeding.
3. **Gift Food (`InputAction 0x0E` & `0x10`, `CitizenAction 9`) broken for Guests in Tribe Rivals:**
   - `BT_GiftFood` enter (`0x00DB00C0`) and tick (`0x00DBB7D0` cases 2, 6, 0x0F, 0x10) contain 5 `citizen->IsPlayerOwned()` checks. For a Tribe Rivals Guest whose citizens belong to an NPC-flagged rival tribe on Host, `BT_GiftFood` drops the basket outside the village and skips `ApplyRelationship(targetTribe, giverTribe, 0x0530CF06, ...)` and the gift truce (`+0x2CC`). Also on `0x10`, `FUN_00da8180` inspects frozen `ai+0x1D8` on Guest mirrors.

## Root cause
- Missing sync of `cTribe+0x2C0` and pen/basket creation (`0x00C90080`) in `tribe.cpp` / `wsync.cpp`.
- `social.cpp:1609, 1862` gate `cSpeciesRelationshipManager` to Creature Stage only.
- `tribe_rivals.cpp` lacks an `IsPlayerOwned` spoof for `BT_GiftFood` (`0x00DB00C0` / `0x00DBB7D0`).

## Fix
- Synced `cTribe+0x2C0` egg basket food and triggered `cTribe_SetupDomesticatedHerd` (`0x00C90080`) on Guests via `kAnimPenEggs = 23` in `mods/coop/tribe.cpp` and `mods/coop/tribe_logic.h` (`f6555875`).
- Enabled `cSpeciesRelationshipManager` (`MSG_SPECIES`) table sync in Tribe Stage alongside Creature Stage in `mods/coop/social.cpp` (`tick()`, `on_message()`, `87a24c3f`).
- Extended `should_spoof_rivals_citizen_bt()` and `cons_spoof_tribe_for_citizen()` in `mods/coop/tribe_logic.h` and `mods/coop/tribe.cpp` (`5f9bef23`) to spoof `IsPlayerOwned` (`h_TribeIsPlayerOwned`, `h_ToolIsPlayerOwned`, `h_FoodMatIsPlayerOwned`) during `BT_GiftFood` (`0x0462855Eu` / `Action 9`) for Tribe Rivals Guests.
- Verification scope: New C++ unit test `v087_tribe_wave1_logic()` in `tests/tribe_tests.cpp` (`ce416638`) + `make test` + broad live SPORE-lab PASS (`out/lab/20261209-143934` `tribe_coop`; `144554` `rivals_tribe`; `145728` `rivals_tribe_abilities_pets`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-143934 (tribe_coop), out/lab/20261209-144554 (rivals_tribe), out/lab/20261209-145728 (rivals_tribe_abilities_pets).

## History
- 2026-12-09: opened from Pass 3 exhaustive unhooked-actions census.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
