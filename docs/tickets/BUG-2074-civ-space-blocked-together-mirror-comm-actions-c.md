---
id: BUG-2074
title: civ, space: blocked Together/mirror comm actions close Comm Screen cleanly and suppress phantom NPC Civ requests on Guests
status: fixed
kind: freeze
stage: Civ, Space
reported: 2026-12-23
source: player report (Civ stage)
role: guest
versions: 0.8.10.1
fixed_in: 0.8.10.2
branch: main
commits: 0de562a4
tests: make test
signature:
docs:
related: BUG-1781, BUG-1646
---

## Report
In Civ stage Together mode, when the Host received an NPC diplomacy option picker (such as another civilization requesting to declare war on a third nation), the Guest sometimes got stuck on a similar prompt with none of the buttons responding to clicks.

## Root cause
Verified via `SporeApp.exe` disassembly and code inspection:
1. `h_CivAI` in `mods/coop/civ_rivals.cpp` only skipped `Civilization_AI` (`0x00BFBD30`) on Guests in Civ Rivals (`civ_rivals::active()`). In Together mode, local Guest NPC AI still ran `0x00BF15F0` (declare-war request dialog `0x18371572`), `0x00BF13B0` (`0x1AA5BFF0`), `0x00BF75E0` (`0x6EECEEF0`), and trade-route proposals (`0x832B3AA4`) on top of synced relations.
2. When a Guest clicked any blocked diplomacy option in Together mode (`together_guest_comm_blocked()` in `mods/coop/civ_rivals_logic.h`), `h_CivCommAction` (`mods/coop/civ_rivals.cpp`) returned early without calling `o_CivCommAction` or closing the Comm Screen UI (`0x00AEA190`: `cCommManager_CloseCommScreen 0x00AE9ED0` + `IMessageManager::MessagePost(0x0490D429)`).
3. On return from `HandleCivCommAction` (`0x00AEB810`), `cCommManager`'s button click handler (`0x00AEBC50`) unconditionally executed `0x00AEA7D0` at `0x00AEBD21`, setting `[cm+0x20] = nullptr` while leaving the Comm Screen UI open on screen. Every subsequent button click hit `if ([cm+0x20] == nullptr) return;` at `0x00AEBC5C..0x00AEBC5E`, softlocking the dialog.
4. `space_diplomacy::h_CommAction` (`mods/coop/space_diplomacy.cpp`) had the exact same early-return softlock via `0x00AEBD49 -> 0x00AEA7D0` when blocking mirror-empire actions in Space.

## Fix
1. Added `close_comm_screen_ui()` mirroring `SporeApp.exe` `0x00AEA190` (`cCommManager_CloseCommScreen` + `IMessageManager::MessagePost(0x0490D429, 0, 0, 0)`) and invoked it before early return in both `civ_rivals::h_CivCommAction` (`mods/coop/civ_rivals.cpp`) and `space_diplomacy::h_CommAction` (`mods/coop/space_diplomacy.cpp`).
2. Added `civ_rivals_logic::together_guest_suppressed_npc_comm_dialog()` (`mods/coop/civ_rivals_logic.h`) and suppressed incoming NPC diplomatic option-picker events (`0x18371572`, `0x1AA5BFF0`, `0x832B3AA4`, `0x6EECEEF0`, `0x822E8DE4`, `0xA1566B04`, `0x2AB3E3AD`) on Guests in Together mode via `h_CreateCivCommEvent` + `h_ShowCommEvent` (`cCommManager_RemoveCommEventPtr`), while keeping NPC Surrender (`0x6B6AD65E`, `0xD9597CC9`), City-Buy (`0xE05D0481`), and player-opened Diplomacy (`0x942BFB93`) working.

## Verification
PASS: `make test` (`civ_tests` unit coverage for `together_guest_suppressed_npc_comm_dialog` and `together_guest_comm_blocked` + ASan/UBSan/TSan + `coop.dll` build).
no-fail-run: binary-verified `SporeApp.exe` Comm Screen state-machine softlock (`0x00AEBC50` / `0x00AEBD21` / `0x00AEA7D0` / `0x00AEA190`) and NPC AI dialog paths (`0x00BF15F0`), covered by unit tests in `tests/civ_tests.cpp`.

## History
- 2026-12-23: opened from Civ stage player report (plus matching Space mirror comm softlock) and fixed in `0de562a4`.
- 2026-12-23: released in 0.8.10.2.
