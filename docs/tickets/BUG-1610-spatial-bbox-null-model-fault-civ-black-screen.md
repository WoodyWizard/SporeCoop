---
id: BUG-1610
title: cSpatialObject::SetBoundingBox dereferences null mpModel (+0x9C) when flag 0x40 (+0x50) is set, causing 117x Civ faults and black-screen 04BF38A7 softlock
status: fixed
kind: bug
stage: Civ
reported: 2026-11-28
source: 4-player Civilization Rivals AI playtest (v0.8.2.5, out/ai-playtest/20261128-010907, fault-guest3-3..117, PLAYTEST-148..153)
role: guest
versions: 0.8.2.5
fixed_in: 0.8.2.6
branch: main
commits: 04e6e3f7
tests: make test, rivals_civ, coop.bboxguard probe
signature: exception 0xC0000005 at 0x00C8949C Simulator::cSpatialObject::SetModelKey+0xAFC (data 0x0000006C)
switch: game.spatial_bbox_null_model
docs:
related: BUG-0667 BUG-1549
---

## Report
During the 6.5-hour 4-player Civilization Rivals AI playtest (`out/ai-playtest/20261128-010907`), `guest3` suffered 117 caught faults (3 per world load/reconnect) at `0x00C8949C` (`data 0x0000006C`). At `07:27:33`, those 3 faults aborted Civ stage-entry frames mid-flight, stranding `guest3` on a permanent black 3D screen with leaked pause `04BF38A7=1` that survived repeated `reconnect_player` calls (`PLAYTEST-148..153`).

## Root cause
In vanilla `cSpatialObject::SetBoundingBox` (`0x00C892F0`, vtable `+0x64`), `0x00C8947A` checks `eax = [esi+0x9C]` (`mpModel`) and jumps to `0x00C89496` when `eax == nullptr`. At `0x00C89496`, if bit `0x40` of `[esi+0x50]` is set, `0x00C8949C` still executes `movss xmm1, [eax+0x6C]` and faults on `0x0000006C`. When a reconnecting Civ guest loads vehicles with placeholder `culture 00000000` (`mpModel == nullptr`, flag `0x40` set), `cModelObject_SetScale` (`0x00C88630`) triggers 3 faults per load, cutting off Civ stage-entry frames before the entry fade and `04BF38A7` pause are cleared.

## Fix
- Added symbol `SporeCoop::SpatialObject_SetBoundingBox=0x00C892F0` in `data/symbols/overrides_dc04aee5.sym`.
- Added `COOP_FIX("game.spatial_bbox_null_model", "BUG-1610", ...)` in `mods/coop/gamefixes.cpp`: when `mpModel (+0x9C)` is null or unreadable and flag `0x40` (`+0x50`) is set, temporarily clears bit `0x40` around the original call so execution takes the safe bbox-radius fallback at `0x00C894AC`, then restores bit `0x40`.
- Added `coop.bboxguard [probe]` console probe and status counter.

## Verification
- PASS run: `out/lab/20261128-125336` (`rivals_civ`, `rivals_creature`, `creature_social_meter` all PASS, 0 faults; both host and guest logs confirmed `game fixes: cSpatialObject::SetBoundingBox null mpModel guard on (BUG-1610)`).
- Unit tests and static guard lint: `make test` PASS.
- no-fail-run: reproduced in 4-player AI playtest `out/ai-playtest/20261128-010907` (`bugs/20261128-020723-fault-guest3-3`, `bugs/20261128-072735-fault-guest3-99`, `bugs/20261128-072804-pause-guest3`).
