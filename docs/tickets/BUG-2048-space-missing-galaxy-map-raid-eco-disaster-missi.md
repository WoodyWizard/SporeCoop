---
id: BUG-2048
title: "Space: missing galaxy-map raid/eco-disaster/mission beacons, on-planet defense HUD, and live eco stabilization banner"
status: fixed
kind: bug
stage: Space
reported: 2026-12-22
source: UI audit + binary census
role: Both
versions: 0.8.9.1
fixed_in: 0.8.9.1
branch: main
commits: a454c512 f13fbbbf
tests: coop_space_eco.py, coop_space_map.py, space_tests.cpp
signature:
docs:
related: BUG-1148, BUG-1224, BUG-1562
---

## Report
Three Space Stage awareness and ecosystem feedback UI gaps existed in co-op:
1. Partners had no galaxy-map visual beacons for a teammate's active pirate/empire raids, colony eco-disasters, or claimed missions (while respecting Space Rivals fog-of-war).
2. On a raided or eco-disaster planet, partners assisting defense lacked a live on-planet HUD counter of remaining raiders or infected creatures.
3. When a partner stabilized a planet's food web while both players were live on the same planet (`space_eco.cpp`), `PlanetEco_AddPlant` / `PlanetEco_AddAnimal` was always called with `player = 0`, suppressing Spore's native food-web stabilization banner and chime.

## Root cause
1. `K_RAID` and `K_MISSION_CLAIM` did not carry eco-disaster kind/remaining count or target star/planet coordinates for `space_map.cpp`, and `spacecoop::draw_overlay` drew no defense status banner.
2. `space_eco.cpp` passed `player = 0` to `PlanetEco_AddPlant` / `PlanetEco_AddAnimal` unconditionally, even for live on-planet sync inside `g_applying` guard.

## Fix
Added `space.events_and_eco_ui` (`BUG-2048`, default `true`) in `mods/coop/spacecoop.cpp`, `mods/coop/space_map.cpp`, and `mods/coop/space_eco.cpp`:
- Extended `K_RAID` (optional 3-byte tail: `u8 event_kind` 0=raid / 1=eco_disaster, `u16 remaining`) and `K_MISSION_CLAIM` (optional 9-byte tail: `u32 target_star`, `u32 target_planet`, `u8 kind=2`) backward-compatibly, relayed local own-colony eco-disasters, tracked `MapEventInfo` under `LIFECYCLE_STATE("spacecoop.events_ui", ...)` + `PLAYER_STATE` with 600 s stale pruning, and counted live raiders/infected via `game::for_each_live_object`.
- Rendered clickable galaxy-map event beacons in `space_map.cpp` (raid red, eco-disaster green, mission cyan, respecting Space Rivals FoW via `spacerivals::can_jump_to_partner`) and an on-planet D3D9 defense HUD status banner in `spacecoop::draw_overlay()`.
- In `space_eco.cpp`, distinguished live on-planet sync from off-planet / initial bulk sync (`g_pending_bulk`) and passed `player = 1` inside `callguard::Hold applying(g_applying)` during live on-planet sync so Spore fires the native food-web stabilization banner and chime without network echo.
- Disable switch: `coop.fix space.events_and_eco_ui off`.

## Verification
- Unit tests (`tests/space_tests.cpp` under ASan/UBSan): verifies legacy & extended `K_RAID` and `K_MISSION_CLAIM` wire codecs, Space Rivals FoW beacon filtering, and raid/eco-disaster HUD formatting.
- Live `SPORE-lab` verification (lanes 4 & 6, 0 faults on Host & Guest): `coop_space_eco.py --live` and `coop_space_map.py` both `RESULT: OK`.
- no-fail-run: missing Space galaxy beacons, on-planet defense HUD, and live eco stabilization banner found by UI audit; legacy behavior preserved behind `coop.fix space.events_and_eco_ui off`.

## History
- 2026-12-22: opened and fixed (`space.events_and_eco_ui`).
