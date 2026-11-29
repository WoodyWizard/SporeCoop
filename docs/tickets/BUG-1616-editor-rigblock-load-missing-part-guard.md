---
id: BUG-1616
title: Creature stage guest crash at 0x00441F3B in EditorRigblock::Load on missing part property list
status: fixed
kind: crash
stage: Creature
reported: 2026-11-29
source: Discord #bug-reports (Alexeimon, crash-20261129-194103.txt)
role: guest
versions: 0.8.2.7
fixed_in: 0.8.2.8
branch: main
commits: d1fcf3fc
tests: coop_v0828_guards, make test
signature: 3010a413:SporeApp.exe+0x41F3B read 0x00000000 (dc04aee5 0x00441F3B, EditorRigblock::Load+0x62B null mpPropList)
switch: content.rigblock_part_guard
docs: docs/re/creations.md
related: BUG-0341 BUG-0354 BUG-0452 BUG-0559 BUG-0873
---

## Report
Discord `#bug-reports` thread `"Crash when guest exits the Creature Editor"` (`Alexeimon`, `crash-20261129-194103.txt`, Steam `3010a413`, `v0.8.2.7`, Creature Rivals): right after the guest exited the Creature Editor (`CRG_Fade_From_Black_Egg` `F4F96E43`), `npc::guest_tick` (`mods/coop/npc.cpp:3122`) called `game::species_by_key` -> `cSpeciesManager::GetSpeciesProfile` -> `EditorRigblock::Load` (`0x00441910`) and crashed with `0xC0000005` reading `0x00000000` at `0x00441F3B` (`SporeApp.exe+0x41F3B`).

## Root cause
Disassembly of `0x00441910` (`EditorRigblock::Load`) and `IBakeManager::vt+0x58` (`0x00415650`) confirmed that `0x00441F1D` sets local `ok = false` when `this->mpPropList` (`+0xC`) is null, but omits a `return` and immediately dereferences `this->mpPropList` at `0x00441F3B`. Even with `BUG-0452` / `BUG-0559`, a creature with an uninstalled part (Creepy & Cute, Bot Parts, modded parts) could still reach `EditorRigblock::Load` through three paths:
1. `model_part_refs()` in `mods/coop/creations.cpp` silently skipped any 4-byte part ID containing a `.bem` RLE byte run (`0xFE n`, `n != 0`), including two real Creepy & Cute parts (`0x3E3A3A37` and `0x78BBEE40`).
2. `SharedLibrary` (`creations_library.cpp`) imported partner PNGs via `ImportPNG` directly into `Pollination.package` without `ensure_content()`.
3. Local/Sporepedia/save species keys called directly by `npc::guest_tick` bypassed `ensure_content()`.

## Fix
- Added `COOP_FIX("content.rigblock_part_guard", "BUG-1616", ...)` in `mods/coop/gamefixes.cpp`: hooked `SporeCoop::EditorRigblock_Load` (`0x00441910`, `thiscall`, `ret 0x20`). Before calling the original function, the guard checks `IBakeManager::vt+0x58(partInstance, partGroup)`; when null, it resolves a verified base-game substitute via `creations::runtime_part_substitute()` (session lookalike -> Creepy & Cute substitute table -> base-game fallback), updates `self+0x1C/+0x20`, and logs a warning instead of crashing at `0x00441F3B`.
- Fixed `model_part_refs()` in `mods/coop/creations.cpp` to decode RLE byte runs inside 4-byte part IDs (marking them `safe=false` for in-place patching) so sender `add_part_descs()` includes lookalike metadata for RLE-compressed part IDs such as `0x3E3A3A37` and `0x78BBEE40`.

## Verification
- PASS run: `SPORE_LANE=4 python3 tools/tests/coop_v0828_guards.py` (`EditorRigblock::Load` hook installed on both host and guest; `coop.rigblockguard probe 3E3A3A37 40626000` resolved to `201EFFC4` `sub_ok=1`; `coop.rigblockguard probe DEADBEEF 40626000` resolved to `0330D834` `sub_ok=1`; 0 faults).
- no-fail-run: pre-fix crash reproduced in Discord report `crash-20261129-194103.txt` (`0xC0000005` at `0x00441F3B` reading null `mpPropList`) and verified structurally by disassembly of `0x00441910`; existing `coop_guest_missing_pack.py` / `coop_unknown_parts.py` already cover the FAIL baseline for `0x00441F3B`.
- Unit tests and linters: `make test` PASS.
