---
id: BUG-2027
title: Tribe: fix Guest spears spawning Civilization religious musical notes VFX/SFX (dmgType 3 to 2) and Guest synced tool huts rendering bright solid red (mbInvalidPlacement 0xA2)
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-22
source: YouTube stream KxAADnVfWVk audit (2026-12-21)
role: client
versions: 0.8.8.7, 0.8.9
fixed_in: 0.8.10
branch: main
commits: 76a25883
tests: tribe_tools_all, rivals_tribe_polish
switch: none (exact SporeApp.exe VFX dmgType and mbInvalidPlacement fix)
signature:
docs:
related:
---

## Report
During Tribal Stage co-op gameplay on a Guest client:
1. Thrown spears relayed from Host spawned Civilization Stage religious musical notes VFX and Civ SFX instead of Tribal spears.
2. Tool huts (such as Throwing Spear racks) synced onto the Guest rendered in bright solid red, as if stuck in an invalid placement state.

## Root cause
Observed via `SporeApp.exe` disassembly and code inspection:
1. `flush_pending_projs_task` (`mods/coop/tribe.cpp`) initialized cosmetic Guest spears via `vcall(proj, 0x58/4, nullptr, 0, 0, 3, owner_comb)` with `dmgType = 3`. At `SporeApp.exe 0x00CC3935..0x00CC3969`, `dmgType == 2` selects the vanilla Tribal spear effect (`0x5CD27DC5`), whereas `dmgType == 3` selects the Civilization religious musical notes effect (`0x91A80211`) and Civ audio. `h_LaunchProj` also relayed any `cArtilleryProjectile` in Tribal mode without checking `game::noun_id(proj) == 0x024270C9u`.
2. `make_player_tool` and `make_tool_in` (`mods/coop/tribe_buildings.cpp`) wrote `F<uint8_t>(tool, 0xA2) = 1`. Because `cTribeTool` embeds `cSpatialObject` at `+0x34`, offset `+0xA2` is `cSpatialObject + 0x6E` (`mbInvalidPlacement`), which `SporeApp.exe 0x00E92A64` uses to apply the bright solid red invalid-placement tint (`[esi + 0x5C] = 1`).

## Fix
- `mods/coop/tribe.cpp`:
  - In `flush_pending_projs_task`, pass `dmgType = 2` to `vt[0x58]` while keeping `minDmg = 0`, `maxDmg = 0`, `mTarget = nullptr`, and `F<float>(proj, 0x538) = 0.0f` so Guest spears render vanilla Tribal spear VFX (`0x5CD27DC5`) with zero damage.
  - In `h_LaunchProj`, filter on `vtable_ok(proj, 0x24) && game::noun_id(proj) == 0x024270C9u` before relaying.
- `mods/coop/tribe_buildings.cpp`:
  - In `make_player_tool` and `make_tool_in`, set `F<uint8_t>(tool, 0xA2) = 0` (`mbInvalidPlacement = false`) while preserving `F<uint32_t>(tool, 0x84) |= 8u`.

## Verification
no-fail-run: live YouTube stream KxAADnVfWVk (02:08:58 red hut, 02:11:16 Civ musical notes) + SporeApp.exe disassembly (`0xCC3935`, `0xE92A64`)
- Host `make test HOSTCXX=clang++` (10/10 parts): PASS
- Live SPORE-lab PASS: `20261222-125529` (`tribe_tools_all`, `rivals_tribe_polish`)

## History
- 2026-12-22: opened.
- 2026-12-22: fixed in 76a25883; verified via `make test HOSTCXX=clang++` and live SPORE-lab (`20261222-125529`, `20261222-130347`, `20261222-130733`).
