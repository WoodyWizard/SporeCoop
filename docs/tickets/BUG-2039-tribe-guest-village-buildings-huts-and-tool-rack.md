---
id: BUG-2039
title: "Tribe: Guest village buildings, huts, and tool racks missing live HP bar updates and damage rollovers"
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
tests: coop_tribe_tools.py, coop_tribe_roster_cards.py, tribe_tests.cpp
signature:
docs:
related: BUG-1855, BUG-1858, BUG-2030
---

## Report
In Tribal Stage, when huts, tool racks, or village structures took damage or were repaired on the Host during raids or combat, the Guest's mirrored structures kept stale full HP and did not display live combat HP rollover bars.

## Root cause
Host combat simulation ran authoritatively on the Host while Guest village buildings were mirrored without delta-synced HP updates or rollover triggers when building HP dropped.

## Fix
Added `tribe.building_hp_sync` (`BUG-2039`, default `true`) in `mods/coop/wire/tribe_anim.h`, `mods/coop/tribe_logic.h`, `mods/coop/tribe_internal.h`, `mods/coop/tribe_buildings.cpp`, and `mods/coop/tribe.cpp`:
- Polled live Tribal hut and tool-rack HP on the Host, delta-synced changes to Guests over `MSG_TRIBE_ANIM`, applied matched HP on Guest structures, and triggered native `Combatant_ShowRollover` (`0x00BFCBC0`) on HP drops so damaged huts and racks show live floating HP bars.
- Disable switch: `coop.fix tribe.building_hp_sync off`.

## Verification
- Unit tests (`tests/tribe_tests.cpp` under ASan/UBSan): verifies building HP delta encoding/decoding, clamping, and rollover drop threshold logic.
- Live `SPORE-lab` verification (lane 4, 0 faults on Host & Guest): `coop_tribe_tools.py`, `coop_tribe_roster_cards.py`, and `coop_tribe_target_ring.py` all `RESULT: OK`.
- no-fail-run: missing Guest Tribal building HP UI identified by static code/binary audit; legacy behavior preserved behind `coop.fix tribe.building_hp_sync off`.

## History
- 2026-12-22: opened and fixed (`tribe.building_hp_sync`).
