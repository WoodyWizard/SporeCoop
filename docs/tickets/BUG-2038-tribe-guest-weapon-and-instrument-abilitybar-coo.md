---
id: BUG-2038
title: "Tribe: Guest weapon and instrument AbilityBar cooldown radial sweep missing"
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
tests: coop_tribe_tools.py, coop_tribe_party_music.py, tribe_tests.cpp
signature:
docs:
related: BUG-1974, BUG-1979
---

## Report
In Tribal Stage, when a Guest triggered weapon or instrument abilities on their villagers, the bottom AbilityBar slots did not show the native radial cooldown sweep because Guest villagers are mirrors that do not run the Host's native ability cooldown timers locally.

## Root cause
`TribeAbility_SelectedCD` (`0x00D200A0`) computes the max `[0..1]` cooldown progress across selected villagers from each citizen's local ability cooldown state. Because Host executes all Tribal actions authoritatively, Guest mirror citizens had 0 local cooldown progress, so the AbilityBar radial sweep never appeared.

## Fix
Added `tribe.ability_cd_sweep` (`BUG-2038`, default `true`) in `mods/coop/wire/tribe_anim.h`, `mods/coop/tribe_logic.h`, `mods/coop/tribe_internal.h`, and `mods/coop/tribe_abilities.cpp` with binary-verified `SporeCoop::TribeAbility_SelectedCD` (`0x00D200A0`):
- Replicated Host per-citizen weapon/instrument ability cooldown timings to Guests via compact `MSG_TRIBE_ANIM` updates and hooked `TribeAbility_SelectedCD` on Guests to return the synchronized `[0..1]` radial sweep progress for selected mirrors.
- Disable switch: `coop.fix tribe.ability_cd_sweep off`.

## Verification
- Unit tests (`tests/tribe_tests.cpp` under ASan/UBSan): verifies ability cooldown packing/unpacking, remaining-fraction decay math, and selected-villager max cooldown selection.
- Live `SPORE-lab` verification (lane 4, 0 faults on Host & Guest): `coop_tribe_tools.py` and `coop_tribe_party_music.py` both `RESULT: OK`.
- no-fail-run: missing Guest UI radial cooldown sweep found by binary audit of `0x00D200A0`; legacy behavior preserved behind `coop.fix tribe.ability_cd_sweep off`.

## History
- 2026-12-22: opened and fixed (`tribe.ability_cd_sweep`).
