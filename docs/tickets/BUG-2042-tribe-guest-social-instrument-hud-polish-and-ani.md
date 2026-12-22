---
id: BUG-2042
title: "Tribe: Guest social instrument HUD polish and animal/egg pen pet visuals missing"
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
tests: coop_tribe_pens.py, coop_tribe_party_music.py, tribe_tests.cpp
signature:
docs:
related: BUG-0856, BUG-1969, BUG-1991
---

## Report
Two remaining Tribal Stage Guest visual gaps were found during full-game UI audit:
1. During Tribal social performances, Guest social HUD feedback needed polish to stay synchronized with Host performance progress and outcome transitions.
2. Domesticated pets and eggs inside the player tribe's animal pen (`cTribe+0x19C4`) and egg pen (`cTribe+0x19C8`) were not consistently synced to Guest pen visuals when domesticated animals joined or produced eggs on Host.

## Root cause
Animal pen pet membership and Tribal social HUD polish cues were driven only on the Host's authoritative simulation without mirroring pen pet state and social UI state to Guests.

## Fix
Added `tribe.social_ui_polish` and `tribe.pen_pets_sync` (`BUG-2042`, default `true`) in `mods/coop/tribe.cpp`, `mods/coop/tribe_animals.cpp`, `mods/coop/tribe_logic.h`, and `mods/coop/tribe_internal.h`:
- Added Tribal social UI polish synchronization (`tribe.social_ui_polish`) so Guest performance HUD feedback matches Host timing and completion cleanly.
- Added domesticated animal pen pet state replication (`tribe.pen_pets_sync`) in `tribe_animals.cpp` so Guests see synced domesticated pets in the player tribe's pen (`cTribe+0x19C4`).
- Disable switches: `coop.fix tribe.social_ui_polish off`, `coop.fix tribe.pen_pets_sync off`.

## Verification
- Unit tests (`tests/tribe_tests.cpp` under ASan/UBSan): verifies pen pet sync encoding/decoding and Tribal social UI state helpers.
- Live `SPORE-lab` verification (lane 4, 0 faults on Host & Guest): `coop_tribe_pens.py` and `coop_tribe_party_music.py` both `RESULT: OK`.
- no-fail-run: missing Guest pen pet & social HUD polish identified by UI audit; legacy behavior preserved behind `tribe.social_ui_polish` and `tribe.pen_pets_sync`.

## History
- 2026-12-22: opened and fixed (`tribe.social_ui_polish`, `tribe.pen_pets_sync`).
