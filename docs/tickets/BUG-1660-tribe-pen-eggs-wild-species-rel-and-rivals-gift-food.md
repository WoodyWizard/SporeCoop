---
id: BUG-1660
title: "Tribe: domesticated pen egg collection (Action 13), wild species relations table, and Tribe Rivals Gift Food (Action 9)"
status: open
kind: bug
stage: Tribe
reported: 2026-12-09
source: Pass 3 exhaustive unhooked-actions census of DoActionGeneric (0x00CD0C20), 0x00C90080, 0x00DB00C0, 0x00DBB7D0, social.cpp
role: guest
versions: 0.8.6
fixed_in:
branch:
commits:
tests:
switch:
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
Pending.

## Verification
Pending.

## History
- 2026-12-09: opened from Pass 3 exhaustive unhooked-actions census.
