---
id: BUG-1684
title: "Tribe Rivals: Host entering Outfitter wipes Guest tribe ownership (NPCs, 2 chieftains, Host species), mid-stage switch leaves locks/ghost wipe, and Host village shows 0 buildings"
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-09
source: YouTube VOD (-xqGYWL9n-Q 00:12:36-00:31:10) + tribe_rivals.cpp / worldobj.cpp audit
role: guest
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: 9c095bb6, ce416638, 81bb5617, 83de8e81, f9f4b22c
tests: rivals_tribe, rivals_tribe_pop_cap, rivals_designs_jump, tests/tribe_rivals_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-1662, BUG-1681
---

## Report
Confirmed live on YouTube VOD (`00:12:36` - `00:31:10`):
1. **Host entering Tribal Outfitter breaks Guest tribe ownership (`00:15:08` - `00:30:26`):** `tribe_rivals.cpp:3315` calls `reset_runtime(true)` immediately when `active()` flips `false` upon Host entering `modes::kEditor`. `reset_runtime(true)` restores NPC species slots and wipes `g_owned[0..3]`, `g_slot_key`, `g_npc_rels`, `g_wipe`; on return, `kWorldChange` (`3252-3259`) clears `g_stored_assign`. Guest's villagers become uncontrollable NPCs, Guest's roster shows 2 chieftains + Host's species, and hatched babies spawn as Host's species.
2. **Mid-stage Together -> Rivals switch leaves Together locks (`Those members are DERMOGEN's`), stale Host portraits in Guest's roster, and false ghost tribe wipe (`00:18:12`):** `apply_guest_perspective` (`1447`) calls `SetPlayerTribe` without rebuilding the Tribal UI roster or clearing selection; `host_wipe_recovery_tick` (`3091, 3125`) checks `live_tribe_members(pt) == 0` with no grace window after assignment/mode switch, firing false `"племя уничтожено"` + PvP shield while 5/6 members and hut are intact.
3. **Host's village shows ZERO tool shacks/buildings on Guest (`00:22:55`, `00:24:40`):** `worldobj.cpp:1375` caps `tribe_tool` sync radius at `150.f` m (Tribe Rivals villages are 200-500 m apart), `worldobj.cpp:496-518` packs `kToolPlayer` from local `t == pt` (swapped on Guest!), and `g_tool_base_done` (`508`) is never reset on perspective swap.

## Root cause
- `tribe_rivals.cpp:3315` resets runtime on temporary editor entry; `1447` skips UI roster rebuild; `3091` lacks post-switch grace period; `worldobj.cpp:496-518, 1375` ignores `tribe_rivals` and enforces 150 m radius.

## Fix
- Preserved Tribe Rivals assignments, species slots, and NPC relations across Tribal Outfitter visits on the same planet via `reset_live_pointers_for_editor()`, `should_reset_runtime_on_inactive()`, and `should_preserve_editor_world_change()` in `mods/coop/tribe_rivals.cpp` and `tribe_rivals_logic.h` (`9c095bb6`).
- Added `clear_tribe_selection()` and deferred `rebuild_perspective_ui_task()` (`TribeStage_RemoveMemberCard`/`AddMemberCard` `0x00CD5190`, minimap, `AbilityBar_Rebuild`) on perspective switch, plus a 10 s post-assignment/editor-return wipe grace window (`kDefaultWipeAssignGraceSec`, `arm_wipe_grace()`) in `mods/coop/tribe_rivals.cpp` / `tribe_rivals_logic.h` (`9c095bb6`).
- Expanded `tribe_tool` sync radius for Tribe Rivals, fixed `kToolPlayer` packing for swapped Guest perspective, and reset `g_tool_base` on perspective swap (`g_tool_prev_swapped`) in `mods/coop/worldobj.cpp` (`83de8e81`).
- Verification scope: New C++ unit tests in `tests/tribe_rivals_tests.cpp` (`ce416638`: Outfitter preservation, same-planet `kWorldChange`, 10 s wipe grace) + `make test` + broad live SPORE-lab PASS (`out/lab/20261209-144554` `rivals_tribe`, `rivals_tribe_pop_cap`; `145728` `rivals_designs_jump`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-144554 (rivals_tribe, rivals_tribe_pop_cap), out/lab/20261209-145728 (rivals_designs_jump).

## History
- 2026-12-09: opened from YouTube VOD `-xqGYWL9n-Q` and Tribe Rivals cluster expansion.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
