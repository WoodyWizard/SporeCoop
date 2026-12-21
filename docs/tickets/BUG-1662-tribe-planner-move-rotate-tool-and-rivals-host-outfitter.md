---
id: BUG-1662
title: "Tribe: Planner move/rotate existing tool shack unsynced, Rivals Guest Outfitter broken in host mode, and stance emote dropped"
status: fixed
kind: desync
stage: Tribe
reported: 2026-12-09
source: Pass 3 exhaustive unhooked-actions census of 0x00D0FCC0, 0x00D10840, 0x00D0C1B0, worldobj.cpp:560, designs.cpp:853
role: guest
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: f6555875, ce416638, 81bb5617, 83de8e81, f9f4b22c
tests: tribe_coop, rivals_tribe, rivals_designs_jump, tests/tribe_tests.cpp, tests/tribe_rivals_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-1642, BUG-1644
---

## Report
1. **Moving or rotating an existing tool shack in Tribe Planner (`0x00D0FCC0` -> `0x00D10840` / `0x00D10F90` / `0x00D0C1B0`):** `worldobj.cpp:560` (`tool_own`) skips already-known tools (`if (g_tool_base.count({l.p, l.id})) return false;`). Moving an existing shack > 2 m on Guest causes `wobj` to treat it as a mismatch, delete the moved shack, and recreate it at Host's old position. Moving <= 2 m or rotating (`0x00D0C1B0`) never syncs in either direction, and newly bought shacks also drop placement orientation.
2. **Tribe Rivals Guest Tribal Outfitter under `creature.mode host` (`0x53850BAE` -> `0x00CDCC90`):** `designs.cpp:853` (`h_EditorReturn`) clears `if (!species::own_mode()) g_oo_result = {};`. In Tribe Rivals under `creature.mode host`, Guest edits their rival tribe outfit locally, but it is never pushed to `species_line`, so Host and other Guests never see the updated outfit.
3. **Minor:** Tribe stance toggle cheer/threaten emote (`0x00CD7330` -> `BT_PostStimulus(0, 8)`) is dropped on Guest mirrors (`h_BTTick` skipped).

## Root cause
- `mods/coop/worldobj.cpp:560` ignores moved/rotated known tools.
- `mods/coop/designs.cpp:853` clears `g_oo_result` whenever `!species::own_mode()`, even in Tribe Rivals where Guest owns an independent tribe.

## Fix
- Hooked `SporeCoop::CommunityEditor_Drop` (`0x00D10F90`) and `CommunityEditor_Rotate` (`0x00D0C1B0`) in `mods/coop/tribe.cpp` (`f6555875`) to relay tool shack move/rotate (`kCmdMoveTool = 8` -> `host_move_tool()`, broadcast via `kAnimToolPose = 24`), and encoded 12-bit quantized yaw (`kToolHasYaw`) + moved known shacks in `mods/coop/worldobj.cpp` (`83de8e81`).
- Updated `h_EditorReturn` in `mods/coop/designs.cpp` (`83de8e81`) to preserve `g_oo_result` in Tribe Rivals even under `creature.mode host`.
- Hooked `SporeCoop::TribeUI_SetStance` (`0x00CD7330`, `h_TribeUISetStance`) in `mods/coop/tribe.cpp` (`f6555875`) to relay Guest stance cheer/threaten emotes via `kCmdStanceEmote = 9` -> `host_stance_emote()`.
- Verification scope: New C++ unit test `v087_tribe_wave1_logic()` in `tests/tribe_tests.cpp` (`ce416638`) + `make test` + broad live SPORE-lab PASS (`out/lab/20261209-143934` `tribe_coop`; `144554` `rivals_tribe`; `145728` `rivals_designs_jump`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-143934 (tribe_coop), out/lab/20261209-144554 (rivals_tribe), out/lab/20261209-145728 (rivals_designs_jump).

## History
- 2026-12-09: opened from Pass 3 exhaustive unhooked-actions census.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
