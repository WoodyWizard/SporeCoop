---
id: BUG-1617
title: Space stage crash at 0x00BBD808 (Planet_MarkPlacementMask) on rival-mirrored planets and respawn
status: fixed
kind: crash
stage: Space
reported: 2026-11-29
source: GitHub issue #225 (Akasaka-boi) and Space Rivals AI playtest (20261128-230004 guest2)
role: both
versions: 0.8.2.7
fixed_in: 0.8.2.8
branch: main
commits: d1fcf3fc
tests: coop_v0828_guards, coop_space_rivals_rejoin_jump, make test
signature: 3010a413:SporeApp.exe+0x7BD808 read 0xA5324980/0xA348E600 (dc04aee5 0x00BBD808, Planet_MarkPlacementMask 0x00BBD410 buffer+0x80000000)
switch: space.planet_mask_guard
docs: docs/re/space.md
related: BUG-1555 BUG-1582 BUG-1567
---

## Report
GitHub issue #225 (`Akasaka-boi`, `SporeCoop-report-20261129-140533.zip` host and `SporeCoop-report-20261129-155829.zip` guest, Steam `v0.8.2.7`, Space Rivals) and our 6-hour 4-player Space Rivals AI playtest (`out/ai-playtest/20261128-230004`, 1.2M caught faults on `guest2`): both host and guest crashed with `0xC0000005` at `SporeCoop::PlanetRecord_EcoLevel+0x858` (`0x00BBD808`) reading `buffer + 0x80000000` (`edx=80000000`, `esi=80000000`) when landing or respawning on a rival-mirrored planet.

## Root cause
`0x00BBD808` lies inside `SporeCoop::Planet_MarkPlacementMask` (`0x00BBD410`, called from `Planet_PlaceCommodityNodes+0xF21` `0x00BC120C`), which normalizes a city position onto a 128x128 cubemap occupancy grid without checking for `|pos| == 0`. While `BUG-1555` sanitized `cCityData::pos` on a guest's own emigrated homeworld in `mods/coop/space_rivals.cpp`, all three `FillPlanetDataForTechLevel(rec, 5)` calls in `mods/coop/space_allies.cpp` (used to mirror rival/ally homeworlds and colonies on both host and guest) did not sanitize city poses, leaving `cCityData::pos == (0, 0, 0)`. Landing or respawning on such a planet produced `ApplyStamp pos (0, 0, 0)` -> `0/0 = NaN` -> `cvttss2si = 0x80000000` -> crash at `0x00BBD808` (and spurious R7 homeworld-destruction blocks on landing).

## Fix
- Exported `spacerivals::sanitize_planet_cities(void* planet_record)` in `mods/coop/space_rivals.h` / `space_rivals.cpp` and called it after all three `FillPlanetDataForTechLevel` calls and `cities_apply()` in `mods/coop/space_allies.cpp`.
- Added `COOP_FIX("space.planet_mask_guard", "BUG-1617", ...)` in `mods/coop/gamefixes.cpp`: hooked `SporeCoop::Planet_MarkPlacementMask` (`0x00BBD410`, `cdecl`) to return `false` safely when `pos` is null, non-finite, or `|pos|^2 < 1e-4`.

## Verification
- PASS run: `SPORE_LANE=4 python3 tools/tests/coop_v0828_guards.py` (`coop.planetmaskguard probe` passed `{0, 0, 0}` into `0x00BBD410` and returned `ret=0 guarded=1` with 0 faults; host jumped to guest's emigrated home star with 0 faults) and `SPORE_LANE=4 python3 tools/tests/coop_space_rivals_rejoin_jump.py` (0 faults).
- FAIL run: reproduced pre-fix in Space Rivals AI playtest `20261128-230004` (`guest2`: 1,227,983 caught faults at `0x00BBD808` reading `buffer + 0x80000000`) and GitHub #225 (`SporeCoop-report-20261129-140533.zip` and `155829.zip`).
- Unit tests and linters: `make test` PASS.
