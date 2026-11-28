---
id: BUG-1615
title: Space stage planet spice types and planet names desync between Host and Guest
status: fixed
kind: bug
stage: Space
reported: 2026-11-28
source: GitHub issue #224 (Akasaka-boi, SporeCoop-report-20261128-212652.zip)
role: both
versions: 0.8.2.5 0.8.2.6
fixed_in: 0.8.2.7
branch: main
commits: e131fc9b
tests: coop_space_spice_names, make test
signature: Same Space planet shows different spice color and planet name on Host vs Guest
switch: space.spice_seed
docs: docs/re/space.md
related: BUG-0747 BUG-1614 BUG-0123 BUG-0185
---

## Report
GitHub issue #224 (`Akasaka-boi`, `SporeCoop-report-20261128-212652.zip`, Space stage on Steam `3010a413` `v0.8.2.5`): Host and Guest see different planet names and different spice colors at the exact same coordinates (e.g., Pink spice vs Blue spice, and different names such as `"Крест"` on Guest vs another name on Host). When Guest later crashed and rejoined, the host's world share replaced the guest's divergent planet names and spice types with the host's while keeping colonies in place.

## Root cause
Static disassembly of `SporeApp.exe` confirmed two independent causes still present in `v0.8.2.6`:
1. **Spice desync:** `GeneratePlanetsForStar` (`0x00BB42A0`) leaves `cPlanetRecord::mSpiceGen` (`+0x198`) zero. Spice is assigned lazily on solar-system entry (`cPlanet::SetRecord` `0x00C718F0 -> 0x00C719A2 -> Simulator::cSpaceTrading::AssignPlanetSpice` `0x0103CA50`), completely outside `RequirePlanetsForStar`. Inside `AssignPlanetSpice`, the game draws `Math::RandomFloat` (`0x00936040`) from the unseeded global RNG (`0x01601760`) and walks `trading->mSpices` (`+0x20`) in its current order accumulating star-type weights (`0x068B6579..0x068B657E`), while `cSpaceTrading::FillNPCStore` (`0x0103CD10`) shuffles `trading->mSpices` in place on every NPC store visit.
2. **Planet name desync:** `h_RandomName` (`Simulator::cSpaceNames::GenerateRandomName` `0x005ED000`) in `mods/coop/spacecoop.cpp` routed all name draws back to the unseeded global RNG (`g.in_names++`) so used-name collision retries could not shift the star-seeded RNG for planet geometry/count. Consequently, any star generated independently after the initial world share always received different planet names on Host and Guest.

## Fix
- Added `COOP_FIX("space.spice_seed", "BUG-1615", ...)` in `mods/coop/spacecoop.cpp`: hooked `Simulator::cSpaceTrading::AssignPlanetSpice` (`0x0103CA50`, `ret 8`). In a co-op session, when `mSpiceGen` is zero or `force != 0`, the hook populates (`SporeCoop::cSpaceTrading_BuildSpiceCommodities` `0x0103C950`) and sorts `trading->mSpices` (`+0x20`) by `(instance, type, group)` via `spacelogic::sort_spice_keys`, and routes `RandomFloat` to a private generator seeded from `PlanetID` (`cPlanetRecord +0x184`) via `spacelogic::spice_seed`. `h_StoreFill` (`BUG-0747`) now also shares `sort_trading_spices`.
- Added `COOP_FIX("space.name_seed", "BUG-1615", ...)` in `mods/coop/spacecoop.cpp`: while `RequirePlanetsForStar` is active (and outside profile/eco draws), `h_RandomName` seeds an isolated per-call `GenState::name_rng` from `(star_seed, ++name_seq, kind)` via `spacelogic::planet_name_seed`, and `h_RandomInt`/`h_RandomFloat` route `GenerateRandomName` draws to `&g.name_rng`. Used-name retries still cannot shift `g.rng` (planet count/kinds/orbits remain untouched), while players using the same game locale get identical planet names.
- Added unit tests in `tests/space_tests.cpp`, live 2-player lab test `tools/tests/coop_space_spice_names.py`, and `coop.space planets <StarID>` detail inspection.

## Verification
- PASS run: `SPORE_LANE=4 python3 tools/tests/coop_space_spice_names.py` (Host and Guest jumped to two ungenerated unvisited free stars `00460024` and `0046002F` in opposite order: 7/7 planets matched identically in PlanetID, kind, spice key, and planet name; `spices_seeded=6`, `names_seeded=7`, 0 faults on both).
- FAIL run (negative control): `SPORE_LANE=4 SPORE_FIX_OFF=space.spice_seed,space.name_seed python3 tools/tests/coop_space_spice_names.py` confirmed mismatch in both spice keys and planet names without the fix.
- Unit tests and linters: `make test` (`space_tests`, `re_lint`, `tickets`, `docs_lint`, `static_guard_lint`) PASS.
