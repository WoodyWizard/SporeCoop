---
id: BUG-1696
title: "GA Play & Edit Ghidra ABI: ApplyImpulse heap corruption, ReactToPowerup 3-arg crash, PROP_ITEM_DROP cast crash, prop position offset, AddMember bool, terraform mpParent wipe, pause token"
status: fixed
kind: bug
stage: Adventure
reported: 2026-12-09
source: Post-v0.8.7 Ghidra ABI Audit (Auditor 2 - 76 symbols, 31 hooks against GOG 2024 SporeApp.exe)
role: both
versions: 0.8.7
fixed_in: 0.8.7.1
branch: main
commits: 4844f267
tests: tests/adventure_tests.cpp, tests/adv_editor_tests.cpp, ga_lab
switch: none (post-v0.8.7 Ghidra ABI fix)
signature:
docs:
related: BUG-1654, BUG-1655, BUG-1656, BUG-1673, BUG-1674
---

## Report
Post-release Ghidra ABI audit of all new v0.8.7 Galactic Adventures Play and Shared Editor hooks/calls identified 7 confirmed native ABI bugs (3 critical crashes/heap corruptions) plus 3 hardening items:
1. **[CRITICAL - HEAP CORRUPTION / CRASH] `mods/coop/adventure.cpp:2177` (`cCreatureBase_ApplyImpulse` `0x00C44830`):** Passes `cCreatureBase*` instead of `cLocomotiveObject*` (`game::cast(target, 0x0116DD1Bu)`) and `float 0.f` instead of `bool false`. The callee interprets `cSpatialObject` transform floats as an `eastl::vector` and calls `GeneralAllocator::delete_` on float bits on any mirrored `AB_KNOCKBACK`.
2. **[CRITICAL - CRASH] `mods/coop/adventure.cpp:109, 1304-1327, 2127` (`ScenarioPowerup_ReactToPowerup` `0x00F23BF0`):** Hooked and called with 2 `__cdecl` arguments instead of 3 `(obj1, obj2, contact*)`. Dropping `contact*` causes an Access Violation at `0x00F23CE0` whenever any player bumps a locked gate.
3. **[CRITICAL - VTABLE CRASH] `mods/coop/adventure.cpp:2112-2118` (`PROP_ITEM_DROP`):** Passes the `cSpatialObject*` returned by `creature_held_item()` directly to `game::set_object_position()`, which expects `cGameData*` and invokes `vt+0x0C`.
4. **[HIGH - GARBAGE POSITIONS / FAULT] `mods/coop/adventure.cpp:1234, 1259, 1287, 1324, 1381, 1406`:** Calls creature-only `game::position()` (`+0xC4`) on non-creature GA props, gates, powerups, and items instead of `game::object_position(obj, p)`.
5. **[HIGH - DIRTY RETURN REGISTER] `mods/coop/adventure.cpp:116, 1551-1554` (`cPosseSimulator_AddMember` `0x00D542E0`):** Declared returning `uint32_t`, but native sets only `AL` (`bool`), leaving upper 24 bits of `EAX` dirty and falsely broadcasting `AB_POSSE_RECRUIT` on failed recruit attempts.
6. **[HIGH - DATA CORRUPTION] `mods/coop/adv_editor.cpp:829-840` (`apply_terraform_props_blob`):** `PropertyList::Read` leaves `mpParent` (`+0x30`) null, and `ScenarioTerraform_LoadProps` unconditionally calls `SetParent(tf->mPropList, pl->mpParent)`, wiping the planet's base parent `PropertyList` on every remote terraform sync. Must save existing `tf->mPropList->mpParent` and restore via `App::PropertyList::SetParent` (`0x006A1710`).
7. **[MEDIUM-HIGH - PAUSE TOKEN COLLISION] `mods/coop/adventure.cpp:92, 662-677` (`kGaPauseToken`):** Unregistered `"SCGA"` (`0x53434741`) aliases slot 0 (`"user toggle"`, flags `7`) instead of Spore's registered `"gameplay"` token (`0x04BF38A7`, slot 1, flags `3`).
8. **[HARDENING]** Clamp `act` before `RebuildScene` and avoid `ClearScene` on failed `ResourceRead` (`adv_editor.cpp:786-803`); pass `game::cast(obj, kSpatialType)` to `o_DestroyCollectedItem` (`adventure.cpp:2090`); sync `BLOB_TERRAFORM` on native Undo/Redo (`adv_editor.cpp:1765, 1806`).

## Root cause
Multiple-inheritance `cGameData*` vs `cSpatialObject*` / `cLocomotiveObject*` pointer offsets, missing 3rd parameter on `ScenarioPowerup_ReactToPowerup`, `bool` vs `uint32_t` return width, and `PropertyList::mpParent` clobbering during `ScenarioTerraform_LoadProps`.

## Fix
- Cast `AB_KNOCKBACK` target via `game::cast(target, kLocomotiveType)` (`0x0116DD1Bu`) and pass `bool false` with finite impulse validation to `cCreatureBase_ApplyImpulse` (`mods/coop/adventure.cpp`).
- Fixed `ScenarioPowerup_ReactToPowerup` hook/trampoline/passthrough to 3-arg `__cdecl(obj1, obj2, contact*)` and passed a zero-initialized stack contact buffer on `PROP_PAD_FX` replay.
- Converted `creature_held_item()` `cSpatialObject*` to `cGameData*` (`kGameDataType`) before `a_DropItem` / `game::set_object_position`; replaced creature-only `game::position()` with `safe_object_pos()` (`game::object_position` + `isfinite`) across all 6 non-creature GA hooks and `poll_building_deaths`; passed `game::cast(obj, kSpatialType)` to `o_DestroyCollectedItem`.
- Changed `cPosseSimulator_AddMember` hook/trampoline return type from `uint32_t` to `bool`; switched `kGaPauseToken` to Spore's registered `"gameplay"` pause token `0x04BF38A7u`.
- In `mods/coop/adv_editor.cpp`, saved and `AddRef`d `tf->mPropList->mpParent` before `ScenarioTerraform_LoadProps`, restored via `App::PropertyList::SetParent` (`0x006A1710`), and `Release`d the guard ref; added `cScenarioResource` header pre-validation + backup/restore on failed `ResourceRead`, `act` clamping, and `BLOB_TERRAFORM` sync on native Undo/Redo; updated `data/symbols/overrides_dc04aee5.sym`.

## Verification
- no-fail-run: Ghidra ABI audit bugs verified via unit tests and full 6-scenario GA Playability Lab run.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (`adventure_tests`, `adv_editor_tests` 405/405, ASan/UBSan/TSan, fuzz, `re_lint`).
- PASS: out/ga-lab/20261209-161757 (`s1..s6`, 0/0 faults across all 6 scenarios, 5/6 PLAYABLE, `s3` 20/21 + 1 non-blocking sky probe warn).

## History
- 2026-12-09: opened from post-v0.8.7 Ghidra ABI audit.
- 2026-12-09: fixed in `4844f267` and verified via unit tests + full GA Lab.
- 2026-12-09: released in 0.8.7.1.
