---
id: BUG-2041
title: "Tribe: Guest roster missing activity badges, under-attack combat glow, baby growth bar, and expanded target rings"
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-22
source: UI audit + binary census
role: Guest
versions: 0.8.9.1
fixed_in: 0.8.9.1
branch: main
commits: a454c512 3261282b
tests: coop_tribe_roster_cards.py, coop_tribe_target_ring.py, tribe_tests.cpp
signature:
docs:
related: BUG-0570, BUG-1987
---

## Report
In Tribal Stage right-rail villager roster and world target rings, four visual gaps appeared on Guests:
1. Villager portrait activity icons (`TribeRoster_ActivityStatus 0x00CCA550`) stayed blank/idle on Guest mirror villagers because their BT/action queue only runs on Host.
2. Partner villager roster cards lost their red under-attack combat glow (`citizen+0x629`) when deselected by `tribe.roster_select_own` (`BUG-1987`), which hardcoded card state `0` instead of preserving combat highlight state.
3. Baby villager growth progress bars (`TribeBaby_GrowthProgress 0x00CC5280`, widget `0x3DEA7F0`) stayed at 0% on Guests because `cNpcTribeController+0x60` only advances on Host.
4. Target rings under gathered/interacted targets needed fuller mirror target coverage beyond basic combat targets.

## Root cause
Guest mirrors lack Host AI BT state and `cNpcTribeController` baby timers, while `h_TribeRosterSyncCard` / `h_TribeRosterHandleMsg` unconditionally posted state `0` for unselected partner cards without checking `citizen+0x629`.

## Fix
Added `tribe.roster_and_rings_ui` (`BUG-2041`, default `true`) in `mods/coop/wire/tribe_anim.h`, `mods/coop/tribe_logic.h`, `mods/coop/tribe_internal.h`, `mods/coop/tribe_selection.cpp`, and `mods/coop/tribe.cpp` with binary-verified `SporeCoop::TribeRoster_ActivityStatus` (`0x00CCA550`, `__stdcall`) and `SporeCoop::TribeBaby_GrowthProgress` (`0x00CC5280`, `__stdcall`):
- Host samples native `o_ActivityStatus(c)`, `c+0x629` in-combat flag, and `o_BabyGrowth(c)` for babies and delta-sends them via `MSG_TRIBE_ANIM` (`kAnimRosterUi`).
- Guest hooks `TribeRoster_ActivityStatus` and `TribeBaby_GrowthProgress` to return synced Host values for mirror villagers and mirrors `c+0x629` for under-attack flashes.
- Preserved partner under-attack card state via `tribe_logic::roster_card_unselected_state(fix, in_combat)` in `h_TribeRosterSyncCard` and `h_TribeRosterHandleMsg`.
- Expanded Guest target-ring coverage in `tribe.cpp`.
- Disable switch: `coop.fix tribe.roster_and_rings_ui off`.

## Verification
- Unit tests (`tests/tribe_tests.cpp` under ASan/UBSan): verifies `pack_roster_ui_flags` / `unpack_*`, baby growth percentage packing, and `roster_card_unselected_state` combat-glow preservation.
- Live `SPORE-lab` verification (lane 4, 0 faults on Host & Guest): `coop_tribe_roster_cards.py` and `coop_tribe_target_ring.py` both `RESULT: OK`.
- no-fail-run: missing Guest roster activity/combat/baby UI discovered by binary audit of `0x00CCA550`/`0x00CC5280`; legacy behavior preserved behind `coop.fix tribe.roster_and_rings_ui off`.

## History
- 2026-12-22: opened and fixed (`tribe.roster_and_rings_ui`).
