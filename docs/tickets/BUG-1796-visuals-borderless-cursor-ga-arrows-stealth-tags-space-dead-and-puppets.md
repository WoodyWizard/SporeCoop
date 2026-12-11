---
id: BUG-1796
title: "Puppets & Overlays Visuals: Borderless 3D cursor misalignment (VIS-07), GA missing partner arrows/blips/HP (VIS-08), Rivals sneak/cloak nametag leak (VIS-09), Space UFO missing PF_DEAD & fallback puppet no-retry (VIS-10), solar-system nametag offset (VIS-14), Cell spawn flash & on_remote_anim guard (VIS-22)"
status: open
kind: bug
stage: All
reported: 2026-12-11
source: Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (4fa2cad9) (VIS-07, VIS-08, VIS-09 (coop.cpp), VIS-10, VIS-14, VIS-22 (modes.cpp, puppets.cpp))
role: both
versions: 0.8.7.4
fixed_in:
branch: main
commits:
tests:
switch:
signature:
docs:
related:
---

## Report
1. VIS-07 (`modes.cpp:1888`): `mouse_on_planet` passes unscaled client pixels to `GetCameraToPoint` in borderless windowed mode (and skips Tribe center fallback).
2. VIS-08 (`coop.cpp:1770,1964`): `find_targets()` excludes `kScenario` (no GA arrows/blips) and nametags omit GA HP.
3. VIS-09 (`coop.cpp:1948`): Rivals sneaking (`PF_SNEAKING`) and cloaked enemies still show floating nametags.
4. VIS-10 (`modes.cpp:847`, `puppets.cpp:106-143`): Space `space_fill()` never sets `PF_DEAD`, lacks Space live-drift check, and fallback puppets never retry reconciliation.
5. VIS-14 (`coop.cpp:1953`): solar-system Space nametags offset horizontally instead of `+Z`.
6. VIS-22 (`modes.cpp:1642`, `puppets.cpp:1575`): `cell_spawn` flashes unscaled/unrotated; `on_remote_anim` ignores `to_target` and lacks `frame_world_now()` guard.

## Root cause
Verified directly in SporeCoop HEAD `4fa2cad9` (`v0.8.7.4`) source, design specs (`docs/03-gameplay.md`, `docs/07-modes.md`, `docs/08-ui.md`, `docs/09-coop-design.md`, `docs/11-rivals.md`), GOG 2024 `SporeApp.exe` disassembly, and live `SPORE-lab` run `20261211-002953`.

## Fix
Scale client coords to viewport in `mouse_on_planet` (+ Tribe fallback); include `kScenario` Play in `find_targets()` and nametag HP; hide Rivals enemy nametags when sneaking/cloaked; set `PF_DEAD` in `space_fill`, check `+0x780` in `puppets.cpp`, and retry fallback reconciliation with backoff; offset solar-system tags along `+Z`; apply scale/quat in `cell_spawn` and guard `on_remote_anim`.

## Verification
- Unit tests (`make -j$(nproc) all && make -j$(nproc) test`) covering all state/wire/logic fixes under ASan, UBSan, TSan, and fuzz decoders.
- Live multi-instance `SPORE-lab` verification across affected stages.

## History
- 2026-12-11: opened from Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (`4fa2cad9`).
