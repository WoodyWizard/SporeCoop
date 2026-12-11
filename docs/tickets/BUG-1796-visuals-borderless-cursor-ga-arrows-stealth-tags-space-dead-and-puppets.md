---
id: BUG-1796
title: "Puppets & Overlays Visuals: Borderless 3D cursor misalignment (VIS-07), GA missing partner arrows/blips/HP (VIS-08), Rivals sneak/cloak nametag leak (VIS-09), Space UFO missing PF_DEAD & fallback puppet no-retry (VIS-10), solar-system nametag offset (VIS-14), Cell spawn flash & on_remote_anim guard (VIS-22)"
status: fixed
kind: bug
stage: All
reported: 2026-12-11
source: Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (4fa2cad9) (VIS-07, VIS-08, VIS-09 (coop.cpp), VIS-10, VIS-14, VIS-22 (modes.cpp, puppets.cpp))
role: both
versions: 0.8.7.4
fixed_in: unreleased
branch: main
commits: 2810c387, 32a8a87e
tests: make test, smoke, adventure_duo, rivals_cell, rivals_creature, rivals_space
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
- no-fail-run: code-verified borderless cursor scaling, GA arrows/HP, stealth/cloak nametag hide, Space `PF_DEAD` & fallback retry, solar-system tag `+Z`, and Cell spawn/anim guards (`VIS-07..10,14,22`).
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab `smoke` (`20261211-013529`, 14/14), `adventure_duo` (`20261211-014143`), `rivals_creature`, `rivals_space` (`20261211-014940`), `rivals_cell` (`20261211-015806`), 0 faults.

## History
- 2026-12-11: opened from Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (`4fa2cad9`).
- 2026-12-11: fixed (2810c387, 32a8a87e) and verified via full `make test` (10/10) and live SPORE-lab verification (37/37 passed, 0 faults).
