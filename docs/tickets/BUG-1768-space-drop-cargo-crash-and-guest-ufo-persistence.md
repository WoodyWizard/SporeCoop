---
id: BUG-1768
title: "Space Together Drop Cargo 0xC0000005 crash in spacerivals::count_spice_items (dereferencing cSimulatorSpaceGame::Get as ::ptr) and guest spaceship reset on rejoin"
status: fixed
kind: crash
stage: Space
reported: 2026-12-10
source: GitHub #228 (Evillkiss, v0.8.7.2, crash-20261210-225726.txt/.dmp and crash-20261210-225951.txt/.dmp)
role: both
versions: 0.8.7.2, 0.8.7.3
fixed_in: 0.8.7.4
branch: main
commits: 09446061
tests: make test, space_allies, rivals_space, space_null_empire
switch:
signature: 0xC0000005 at coop.dll+0x4578DC / 0x00000004 via spacerivals::count_spice_items <- spacerivals::h_OnUseTool <- Simulator::cToolManager::GetStrategy+0x21
docs:
related: BUG-1531, BUG-1475, BUG-1732
---

## Report
1. **[CRITICAL - INSTANT CRASH] Drop Cargo in Space Together (`mods/coop/space_rivals.cpp:649`, `h_OnUseTool` / `count_spice_items`):**
   - Reported in GitHub #228 by Evillkiss (Player 2 `MuSaTo` on v0.8.7.2, reproduced twice at `22:57:26` and `22:59:51` while deploying creatures from the ship's cargo hold onto a planet).
   - Symbolizing `coop.i1.1.dll+0x4578DC`, `+0x4578EB`, and `+0x453DB0` against `SporeCoop-0.8.7.2-debug-symbols.tar.xz` pinpointed `spacerivals::count_spice_items(void*)` (`space_rivals.cpp:615-617`) called from `spacerivals::h_OnUseTool` (`space_rivals.cpp:649-652`).
   - Crash 1 read `0x0000005C` (`ecx = 0`), Crash 2 executed `0x00000004` (`edi = 0x0043CD9E`) inside `vcall<int>(inv, 0x5C / 4)`.
2. **[MEDIUM - UX/PERSISTENCE] Guest spaceship resets to Host's ship after crash/restart rejoin (`mods/coop/civ_arrival.cpp:621`):**
   - After crashing and restarting Spore in Space Together, Player 2 loads the Host's Space save and ends up flying the Host's spaceship until opening the Colony/Spaceship Editor to switch back, because `g_pending_guest_ufo` is stored only in RAM (unlike `own_captain.cpp`, which persists the guest's chosen captain per world in `worlds.ini`).

## Root cause
1. In `mods/coop/space_rivals.cpp:3104`, `a_SpaceGame` is resolved to `Simulator::cSimulatorSpaceGame::Get` (a cdecl function pointer, called via `cdecl_call<void*>(a_SpaceGame)` at lines 1246, 1448, 1549, and 2954). In `h_OnUseTool` at line 649 (triggered on every `spacelogic::kToolDropCargo` use in Space Together), the code erroneously dereferenced `*(void**)a_SpaceGame` instead of calling `cdecl_call<void*>(a_SpaceGame)`, treating the x86 machine code of `cSimulatorSpaceGame::Get` as a `cSimulatorSpaceGame*` pointer and reading garbage at `+0x40` as `cPlayerInventory*`. A full-codebase cluster scan across all 160 `mods/coop/*.cpp` files confirmed this was the sole `::Get` function-symbol dereference.
2. In `mods/coop/civ_arrival.cpp`, `g_pending_guest_ufo` was kept only in memory and cleared on restart/session end, never persisted to `worlds.ini`.

## Fix
1. In `mods/coop/space_rivals.cpp`:
   - Call `cdecl_call<void*>(a_SpaceGame)` in `h_OnUseTool` (`kToolDropCargo` spice-drop hint) instead of dereferencing `*(void**)a_SpaceGame`.
   - Validate `void* vt = *(void**)inv; if (!vt || !readable(vt, 0x64)) return 0;` in `count_spice_items()` before invoking virtual slots `0x5C` / `0x60`.
2. In `mods/coop/ship_editor_logic.h` and `mods/coop/civ_arrival.cpp`:
   - Persist Space Together guest spaceship instance IDs per world in `worlds.ini [guest_ufo]` via `creations::world_note_set("guest_ufo", world, inst)` when captured from the Civ -> Space ship editor or adopted after editing/switching ships in Space, rejecting `0` and `0x7Dxxxxxx` remapped host keys, and clearing the note if the guest explicitly switches back to the host's ship.
   - Automatically restore the saved guest spaceship on Space Together entry / rejoin after crash or restart via `creations::world_note("guest_ufo", world)` and `Empire_SetSpacecraftKey`.

## Verification
- no-fail-run: crash offsets (`coop.dll+0x4578DC`, `+0x4578EB`, `+0x453DB0`) symbolized directly against `SporeCoop-0.8.7.2-debug-symbols.tar.xz` (`spacerivals::count_spice_items <- spacerivals::h_OnUseTool`), cluster-scanned all 160 `mods/coop/*.cpp` files confirming no other `::Get` function-pointer dereferences, and verified guest UFO persistence logic under ASan/UBSan.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts including new `tests/civ_tests.cpp` cases).
- PASS: SPORE-lab `space_allies`, `rivals_space`, `space_null_empire` (lanes 2/3/4, run `20261210-204141`, 3/3 passed, 0 faults).

## History
- 2026-12-10: opened from GitHub #228 (Evillkiss v0.8.7.2 crash reports and logs).
- 2026-12-10: fixed (`09446061`) and verified via full unit/ASan/TSan/fuzz/lint suite and live SPORE-lab Space tests (`20261210-204141`); released in 0.8.7.4.
