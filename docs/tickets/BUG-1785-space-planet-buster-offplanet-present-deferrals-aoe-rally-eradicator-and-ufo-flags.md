---
id: BUG-1785
title: "Space Mechanics & Stability: Off-planet Planet Buster sets IsMoon flag (SPACE-02), Present-thread mutations in trade/contracts/rivalry (SPACE-03), AoE repair altitude & stuck Rally flag (SPACE-16), Eradicator drops (SPACE-17), UFO flag persistence/UAF (VIS-16)"
status: open
kind: crash
stage: Space
reported: 2026-12-11
source: Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (4fa2cad9) (SPACE-02, SPACE-03, SPACE-16, SPACE-17, VIS-16)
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
1. SPACE-02 (`spacecoop.cpp:3626,4416`): off-planet `SW_BUSTER_FIN` sets `cPlanetRecord +0x2C |= 0x4` (`IsMoon`!) instead of destroying the planet and has no rejoin replay.
2. SPACE-03 (`space_trade.cpp`, `space_contracts.cpp`, `space_rivalry.cpp`): heavy inventory/mission/TakeDamage mutations run synchronously in Present.
3. SPACE-16 (`spacecoop.cpp:4743-4767`): `TFX_AOE_REPAIR`/`TFX_RALLY_CALL` use Euclidean `< 90.f` ignoring planet zoom altitude, and Rally Call bit 3 never expires.
4. SPACE-17 (`space_eco.cpp:1022,1332`): `K_ECO_MUTATE` drops while off-Space and `tick()` skips live `cur_pid` eradication.
5. VIS-16 (`spacecoop.cpp:3164,4640`): `TFX_UFO_FLAG` cloak/shield lost on respawn/transition and lacks `space_puppet_ok` liveness check.

## Root cause
Verified directly in SporeCoop HEAD `4fa2cad9` (`v0.8.7.4`) source, design specs (`docs/03-gameplay.md`, `docs/07-modes.md`, `docs/08-ui.md`, `docs/09-coop-design.md`, `docs/11-rivals.md`), GOG 2024 `SporeApp.exe` disassembly, and live `SPORE-lab` run `20261211-002953`.

## Fix
Inspect `cSimPlanetHighLOD_PlanetBusterFinish` (`0x00FFB030`) and apply real destroyed planet state + epoch replay ledger (never setting `IsMoon`); defer trade/contract/rivalry engine mutations via `run_outside_frame` + epoch; use `repair_distance()` and auto-expire Rally Call bit 3; queue off-Space Eradicator & flush on `cur_pid`; track active partner UFO flag masks & guard with `space_puppet_ok`.

## Verification
- Unit tests (`make -j$(nproc) all && make -j$(nproc) test`) covering all state/wire/logic fixes under ASan, UBSan, TSan, and fuzz decoders.
- Live multi-instance `SPORE-lab` verification across affected stages.

## History
- 2026-12-11: opened from Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (`4fa2cad9`).
