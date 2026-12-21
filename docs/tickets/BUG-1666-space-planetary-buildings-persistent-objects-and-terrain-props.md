---
id: BUG-1666
title: "Space: all 8 cPlaceObjectToolStrategy planetary buildings, cPlanetRecord+0x134 persistent objects, and Swarm 0x05E667A2 terrain props unhooked"
status: fixed
kind: desync
stage: Space
reported: 2026-12-09
source: Pass 3 exhaustive unhooked-actions census of cPlaceObjectToolStrategy::OnHit (0x0105BC40), 0x00FF8410, 0x0102B790, 0x01051860
role: both
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: 7b4224cd, 476ccb62
tests: space_coop, space_play, space_editor_colonies, tests/space_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-1647, BUG-1648, BUG-1665
---

## Report
1. **All 8 planetary colony/support buildings placed via `cPlaceObjectToolStrategy::OnHit` (`0x0105BC40` -> `FUN_00FF8410` / `FUN_0102B790`) are 100% unsynced:**
   - **Uber Turret (`0xE4EC3F34`)**: Guest's turret/UFO is invisible to Host; Host's turret UFO vanishes on Guest after leaving/reloading the planet.
   - **Spice Storage (`0xB4150FEB`)**: Local-only building causes colony spice cap mismatch (5 vs 10) with `space_planets.cpp` `K_SPICE`.
   - **Bio Protector (`0xF55D419A`) & Bio Stabilizer (`0xB7D22F27`)**: Partner's galaxy still triggers eco-disasters.
   - **Happiness Booster (`0x4A1E2E7B`) & Loyalty Booster (`0x44B420E4`)**: Local-only buffs and models.
   - **Embassy (`0x3AAB4C0E`)**: Initial relationship event syncs via `space_diplomacy.cpp`, but the Embassy building on `cPlanetRecord+0x134` is missing on partner.
   - **Wildlife Sanctuary (`0x405DC1DF`, sets `planetRec+0x2C |= 0x800` + Swarm msg `0x0643D5CB`)**: Planet becomes a sanctuary only locally.
2. **Entire `cPlanetRecord+0x134..0x138` persistent planet object table (stride `0x2C`, loaded on landing by `FUN_00FF96B0`) is unsynced:** Also stores Monoliths (`flags & 0x80`), Supersizer Epics (`flags & 0x04`), dropped planetary artifacts/creatures (`flags & 0x40`), and persistent weather emitters (`flags & 0x08`).
3. **Persistent terrain props Swarm message `0x05E667A2` (`cToolManager::HandleMessage` `0x01051860` -> `terrain->vt[0x54/4]`):** `spacecoop.cpp` `h_ToolMsg` only intercepts `0x04A32D09` (Sculpt), so Volcanoes, Atmosphere Generators/Freezers, Drought Generators, Ice Storms, and Asteroid/Comet impact crater props never appear on partners (only T-score deltas sync).

## Root cause
- `cPlaceObjectToolStrategy::OnHit` (`0x0105BC40`) and `cPlanetRecord+0x134..0x138` have zero hooks or sync messages.
- `spacecoop.cpp` `h_ToolMsg` (`0x01051860`) ignores `0x05E667A2` and `0x0643D5CB`.

## Fix
- Hooked `SporeCoop::Planet_PlaceBuilding` (`0x00FF8410`, `h_PlaceBldg`) and `SporeCoop::Planet_PlaceUberTurret` (`0x0102B790`, `h_PlaceUber`), and intercepted Swarm messages `0x05E667A2` (`kMsgTerrainStamp`) and `0x0643D5CB` (`kMsgSanctuary`) in `h_ToolMsg` in `mods/coop/spacecoop.cpp`.
- Synced all 8 planetary buildings, Uber Turrets, Wildlife Sanctuary (`planetRec+0x2C |= 0x800`), and persistent terrain stamp props over `K_PLACE_OBJECT` (`98`), applying live on-planet and queuing off-planet entries in `g_pending_place_objs` applied on landing via `world_tools_tick()`.
- Verification scope: `tests/validate_tests.cpp` manifest update (`7b4224cd`) + `make test` + broad live SPORE-lab PASS (`out/lab/20261209-143934` `space_coop`, `space_play`; `144554` `space_editor_colonies`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-143934 (space_coop, space_play), out/lab/20261209-144554 (space_editor_colonies).

## History
- 2026-12-09: opened from Pass 3 exhaustive unhooked-actions census.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
