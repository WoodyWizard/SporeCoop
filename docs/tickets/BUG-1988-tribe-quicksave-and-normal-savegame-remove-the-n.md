---
id: BUG-1988
title: Tribe: quicksave and normal SaveGame remove the nearby live co-op epic creature
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-20
source: Discord #general (2026-12-20)
role: host
versions: 0.8.9
fixed_in: 0.8.9.1
branch: main
commits: aa0b934b
tests: tribe_epic, tribe_editor_world, make test
signature:
docs:
related: BUG-1858
---

## Report
In Tribe Stage, pressing quicksave (Ctrl+S) or saving the game deletes the nearby live co-op epic creature instead of keeping it in the world.

## Root cause
`tribe::before_save()` (registered via `spaceext::on_save(before_save)`) destroyed `g_epic` on every `SaveGame` to avoid serializing an untracked co-op epic into `.spo` save files. The `BUG-1858` stash (`g_epic_stash`) only re-spawned the epic when `saw_editor == true`, so Ctrl+S quicksaves, Pause -> Save, autosaves, and world-share saves permanently removed the live epic from the world.

## Fix
- `mods/coop/tribe.cpp`, `mods/coop/tribe_internal.h`: replaced destructive `before_save()` + `spaceext::on_save(before_save)` with in-place `savestrip` compaction (`epic_save_strip_start`/`epic_save_strip_end` invoked from `tribe::save_start`/`save_end`, plus creature class `0x18EB45Eu` in `save_filter`). This keeps `g_epic` 100% live in memory across Ctrl+S quicksaves, Pause -> Save, autosaves, world shares, and Outfitter transitions while omitting it cleanly from the serialized `.spo` save file.
- `mods/coop/tribe_debug.cpp`: exposed `saved_out=%u` in `coop.tribe epic herds` diagnostics to verify in-place save stripping directly in lab tests.
- `tools/tests/coop_tribe_epic.py`, `tools/tests/coop_tribe_editor_world.py`: updated assertions to verify that `g_epic` stays alive and tracked across host `SaveGame` and world shares while `saved_out` increments and the guest's loaded world after `coop.leave` contains no untracked co-op epic.

## Verification
- no-fail-run: destructive removal path directly verified in `tribe::before_save()` (registered on every `SaveGame`) and replaced by in-place `savestrip` verified live in `SPORE-lab` on both quicksave and world-share paths.
- PASS `make test` and `tools/tests/binary_truth_check.py`.
- PASS live `SPORE-lab` `tribe_epic` (65 s, `saved_out=2 -> 4`, `tracked=234E3A28` preserved across `SaveGame`, 0 faults) in `out/lab/20261220-182623`.
- PASS live `SPORE-lab` `tribe_editor_world` (61 s, `saved_out=0 -> 1`, `tracked=11FFBCE8` preserved across share save, guest `live_epics=0` after leave, 0 faults) in `out/lab/20261220-182758`.

## History
- 2026-12-20: opened from Discord #general report.
- 2026-12-20: fixed in `aa0b934b` and verified with live `SPORE-lab` runs (`out/lab/20261220-182623`, `out/lab/20261220-182758`).
- 2026-12-20: released in 0.8.9.1.
