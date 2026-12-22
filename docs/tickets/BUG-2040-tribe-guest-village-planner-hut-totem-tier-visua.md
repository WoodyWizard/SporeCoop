---
id: BUG-2040
title: "Tribe: Guest Village Planner hut/totem tier visuals and Outfitter tier flags out of sync"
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
tests: coop_tribe_tools.py, coop_tribe_pens.py, tribe_tests.cpp
signature:
docs:
related: BUG-1620, BUG-1858
---

## Report
In Tribal Stage, when the player tribe upgraded hut tiers / totems after allying or conquering rival tribes, Guests could see outdated totem/hut visuals in the Village Planner or miss Outfitter tier unlock flags (`0x575E6E1..3`).

## Root cause
Hut tier synchronization updated population cap without consistently refreshing the Guest's totem/planner state and Outfitter tier upgrade flags (`0x575E6E1..3`) across Together and Rivals modes.

## Fix
Added `tribe.planner_totem_sync` (`BUG-2040`, default `true`) in `mods/coop/tribe_buildings.cpp`, `mods/coop/tribe_rivals.cpp`, `mods/coop/tribe.cpp`, and `mods/coop/tribe_internal.h`:
- Synced Village Planner hut/totem tier visuals and exposed `tribe::sync_outfitter_flags_for_tier(uint32_t tier)` invoked on both Together and Rivals tier updates so Guests see accurate totems and Outfitter unlocks immediately.
- Disable switch: `coop.fix tribe.planner_totem_sync off`.

## Verification
- Unit tests (`tests/tribe_tests.cpp` under ASan/UBSan): verifies hut/totem tier and Outfitter flag mapping.
- Live `SPORE-lab` verification (lane 4, 0 faults on Host & Guest): `coop_tribe_tools.py`, `coop_tribe_pens.py`, and `coop_tribe_roster_cards.py` all `RESULT: OK`.
- no-fail-run: missing Guest planner totem & Outfitter tier flag sync found by UI audit; legacy behavior preserved behind `coop.fix tribe.planner_totem_sync off`.

## History
- 2026-12-22: opened and fixed (`tribe.planner_totem_sync`).
