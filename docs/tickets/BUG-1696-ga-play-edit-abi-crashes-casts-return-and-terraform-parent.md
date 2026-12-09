---
id: BUG-1696
title: "GA Play & Edit Ghidra ABI: ApplyImpulse heap corruption, ReactToPowerup 3-arg crash, PROP_ITEM_DROP cast crash, prop position offset, AddMember bool, terraform mpParent wipe, pause token"
status: open
kind: bug
stage: Adventure
reported: 2026-12-09
source: Post-v0.8.7 Ghidra ABI Audit (Auditor 2 - 76 symbols, 31 hooks against GOG 2024 SporeApp.exe)
role: both
versions: 0.8.7
fixed_in:
branch:
commits:
tests: tests/adventure_tests.cpp, tests/adv_editor_tests.cpp
switch: none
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
Pending.

## Verification
Pending.

## History
- 2026-12-09: opened from post-v0.8.7 Ghidra ABI audit.
