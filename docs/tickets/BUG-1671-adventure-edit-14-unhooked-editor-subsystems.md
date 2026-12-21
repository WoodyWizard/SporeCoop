---
id: BUG-1671
title: "Galactic Adventures Edit Mode: 14 of 20 editor subsystems unhooked (terrain, planet colors/sliders/flora/music, acts, goals, cast stats/dialogue, waypoints, metadata, Test Play)"
status: fixed
kind: desync
stage: Adventure
reported: 2026-12-09
source: Pass 3 exhaustive unhooked-actions census of cScenarioEditMode, cScenarioTerraformMode, and adv_editor.cpp
role: both
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: d2fdb736, f286d85f, f0db6072
tests: tests/adv_editor_tests.cpp, tools/ga_lab.py
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-1653
---

## Report
`mods/coop/adv_editor.cpp` only hooks and replicates 6 edit operations (`CreateMarker`, `CloneMarker`, `DeleteMarker`, `SyncMarkerTransform`, `AddAct`, `DeleteAct`, `SetCaptainAsset` plus Undo/Redo for those 6). All remaining 14 `cScenarioEditMode` / `cScenarioTerraformMode` edit subsystems are 100% unhooked and immediately desynchronize shared editing:
1. **Terrain sculpting & painting** (`cScenarioTerraformMode::StartHistoryEntry` `0x00F33A90`, `CommitHistoryEntry` `0x00F34400`, brushes `0x00EFEEC0..0x00F00F70`).
2. **Atmosphere, sky, water, beach, cliff colors** (`0x00EE7140`, `0x00EEB940`, `0x00F31FA0..0x00F32090`, `0x00F34380`).
3. **Planet theme presets** (`0x00F0CD40`).
4. **Water level, temperature, atmosphere density, time-of-day sun sliders** (`0x00F3AAA0` -> `0x00F31C20/C80/20E0/3480/1D70`).
5. **Planet flora palette & density** (`0x00EE94A0`, `0x00EE9590`, `0x00EE9740`).
6. **Music, soundscape, sky FX, lighting filter** (`0x00EE8140`, `0x00EE81C0` -> `0x00F35160`).
7. **Act properties** (name, description, time limit, timer win/fail toggle: `0x00EE4290`).
8. **All goal operations** (Add `0x00EE3700`, Delete `0x00F436D0`, Target1/Target2 `0x00EE40E0`, Count/Hidden `0x00EE3440`/`0x00EE4290`, Dialogue `0x00F0BB60`).
9. **Cast / class behavior, attitude, stats, and flags** (awareness, HP, speed, damage, explosion, jump, respawn, visible, invulnerable, dead, same-across-acts: `0x00ECA1D0`, `0x00EDE010`, `0x00EE00E0..0x00EE0C70`, `0x00EE5380`).
10. **Cast rename (`0x00F29250`), custom model/disguise (`0x00EDFAF0`), and cast palette add/replace/delete (`0x00ED4110`/`4640`/`0x00F45480`)**.
11. **Cast dialogue & speech bubbles** (`0x00F0A960` -> `0x00F0A830`, `0x00F0BB60`, `0x00F0BCD0`).
12. **Patrol paths & waypoints** (add/drag `0x00F00730` -> `0x00C68A30`, delete `0x00F02CE0` -> `0x00C683E0`, finish drag `0x00F03320` -> `0x00C68320`).
13. **Captain lock (`+0x175`), captain health multiplier (`+0x170`), and starting posse/crew** (`0x00ED0B40`, `0x00ED6AF0`, `0x00ED4EA0`).
14. **Adventure title, description, tags (`0x00EDB3C0`), Guest Save (`0x00F3D760`), Test Play transition (`0x00ED6620` -> `0x00EF12D0`), and Undo/Redo fallback** for all unhooked operations above.

## Root cause
- `mods/coop/adv_editor.cpp:1752-1778` only installs hooks on marker lifecycle/transform, act add/delete, captain asset, Undo/Redo, and Save.

## Fix
- Added 22 verified GA editor serialization/reload symbols (`ScenarioTerraform_CommitHistory`/`WriteProps`/`LoadProps`/`ApplyChanges`, `ScenarioResource_Write`/`Read`, `ScenarioData_ClearScene`/`PrepareReload`/`RebuildScene`/`PostReload`, `ScenarioEdit_RefreshUI`, `PropertyList_*`, `MemoryStream_*`, `ScenarioMode_SwitchToPlayMode`) in `data/symbols/overrides_dc04aee5.sym` and chunked CRC32-verified blob codecs (`K_ED_BLOB_CHUNK = 10`, `K_ED_TEST_PLAY = 11`, `split_blob()`, `BlobAssembler`, 2 MiB cap) in `mods/coop/adventure_logic.h`.
- Hooked `ScenarioTerraform_CommitHistory` (`0x00F34400`), `ScenarioMode_SwitchToPlayMode` (`0x00EF12D0`), and extended `h_CommitHistory` / `h_Undo` / `send_snapshot_to_peer()` in `mods/coop/adv_editor.cpp` to serialize and reload full `cScenarioResource` and `cScenarioTerraformMode` `PropertyList` blobs across all 14 subsystems (terrain, colors, themes, sliders, flora, music/FX, act props, goals, cast stats/behaviors/renames/dialogue, patrol paths, captain settings, metadata, Undo/Redo, and synchronized Test Play).
- Switch: `adventure.editor_full` (`mods/coop/adv_editor.cpp`, default on).
- Verification scope: New C++ unit test `test_editor_ext_blob_sync_and_wire()` in `tests/adv_editor_tests.cpp` (`f286d85f`) + `make test` + live GA Lab PASS (`out/ga-lab/20261209-150131` `s5_editor_create_and_play`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/ga-lab/20261209-150131 (s5_editor_create_and_play).

## History
- 2026-12-09: opened from Pass 3 exhaustive unhooked-actions census.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
