---
id: BUG-1622
title: Guest crash in Palettes::AdvancedItemViewer::RotateModel+0x3FD on null CreateModel in Civ City Planner
status: fixed
kind: bug
stage: Civ
reported: 2026-12-01
source: Discord #bug-reports (M0ng0r, 2 player bug reports again, SporeCoop-report-20261201-225851.zip)
role: guest
versions: 0.8.2.10
fixed_in: 0.8.3
branch: main
commits: f6cf1b10
tests: civ_host_building, civ_designs, civ_planner_build, make test
signature: exception 0xC0000005 at Palettes::AdvancedItemViewer::RotateModel+0x3FD (0x005F5A6D) writing 0x00000004
switch: game.item_viewer_null_model
docs: docs/re/civ.md
related: BUG-0469 BUG-1157
---

## Report
Discord `#bug-reports` (`M0ng0r`): repeatable guest crash at `Palettes::AdvancedItemViewer::RotateModel+0x3FD` (`0x005F5A6D`, write to `0x00000004`) when opening or updating the Civilization City Planner (`CommunityEditor`) with a raw host building key or unbaked species-line creation key.

## Root cause
`SporeCoop::ItemViewer_CreateModel` (`0x005F5A40`) calls `IModelWorld::CreateModel` and dereferences the returned model pointer (`[eax+4]`) without checking for `nullptr`. When a Civ planner palette tile or city building referenced a raw host design key (or missing species-line creation), `CreateModel` returned null and crashed the guest.

## Fix
- Added symbol `SporeCoop::ItemViewer_CreateModel` (`0x005F5A40`) in `data/symbols/overrides_dc04aee5.sym`.
- Added read-only `creations::local_preview_instance()` lookup across host designs (`0x7D`), host species, and registered species-line packages (`0x7B`) in `mods/coop/creations.{h,cpp}`.
- Hooked `ItemViewer_CreateModel` under `COOP_FIX("game.item_viewer_null_model", "BUG-1622", ...)` in `mods/coop/gamefixes.cpp` to remap preview keys to local registered copies and return `nullptr` cleanly on null `CreateModel` in both `0x26` and `0x22` branches.
- Remapped host/line design keys in `mods/coop/civ_editors.cpp` (`h_Tile`) and `mods/coop/civ.{cpp,internal.h}`, `mods/coop/civ_host.cpp` (`building_model_ok`, `build_in_city`).

## Verification
- `make test` passes (all C++ unit tests and lint checks).
- Wine lab `civ_host_building`, `civ_designs`, `civ_planner_build`: 3/3 PASS; live `coop.itemviewerguard` probe returned `00000000` with `guarded=1` and 0 faults; 25-minute AI playtest on `civ_npc` (`--scenario editors`) completed 338 actions with 0 crashes/faults.
- no-fail-run: crash verified directly from real player dump (`SporeCoop-report-20261201-225851.zip`) and live `coop.itemviewerguard` synthetic null-key probe.
