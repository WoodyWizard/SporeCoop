---
id: BUG-1698
title: "Stages ABI & Lab Regressions: ICF h_GetPlayerTribe 0x00BFC730 guard, Civ ornament +0x450 / UAF, Civ_GetSwTool null crash, BT_GoalSlotStart 32B OOB, rivals_editor_drama & rivals_tribe_wipe"
status: open
kind: bug
stage: Civ
reported: 2026-12-09
source: Post-v0.8.7 Ghidra ABI Audit (Auditor 3 - 162 symbols, 45 hooks) + SPORE-lab out/lab/20261209-153731
role: both
versions: 0.8.7
fixed_in:
branch:
commits:
tests: rivals_editor_drama, rivals_tribe_wipe, tests/civ_tests.cpp, tests/tribe_tests.cpp
switch: none
signature:
docs:
related: BUG-1652, BUG-1658, BUG-1663, BUG-1669, BUG-1684, BUG-1688
---

## Report
Post-release Ghidra ABI audit of Civ, Tribe, Cell, Creature, and Core plus heavy `SPORE-lab` verification caught 4 native ABI bugs, 2 hardening issues, and 2 live lab regressions:
1. **[CRITICAL - ICF TYPE-CONFUSION CRASH] `mods/coop/tribe.cpp:130-135` (`h_GetPlayerTribe` on `0x00BFC730`):** `0x00BFC730` (`MOV EAX, [ECX+0x70]; RET`) is an MSVC ICF-folded getter shared by 31+ unrelated vtable slots and 244+ call sites (e.g., `cSimulatorSpaceGame::GetBadgeManager`). Without verifying `nm == game::noun_manager()`, any `[this+0x70]` getter called while `g_spoof_get_player_tribe != nullptr` returns a `cTribe*`, causing type confusion and crashes.
2. **[HIGH - DANGLING ORNAMENT + UAF] `mods/coop/civ.cpp:1248-1259` (`remove_ornament_near`):** Passes `city + 0x3EC` (buildings layout) instead of `city + 0x450` (ornaments layout) to `Layout_ClearObject`, AND calls `Release()` after `DestroyInstance()` (UAF hazard).
3. **[HIGH - NULL/OOB CRASH] `mods/coop/civ_shots.cpp:121, 129, 142` (`guest_sw_fx` -> `Civ_GetSwTool` `0x00BF18C0`):** `Civ_GetSwTool` dereferences `*(civ+0x470)[sw_type]` with zero null or bounds check, crashing Civ Together whenever an NPC civ launches a superweapon.
4. **[MEDIUM - 28-BYTE STACK OOB READ] `mods/coop/player_rules.cpp:558-559` (`BT_GoalSlotStart` `0x00BCA980`):** Passes `&dur` (4 bytes) to a callee that copies 32 bytes (`rep movsd` x 8).
5. **[HARDENING]** `mods/coop/tribe.cpp:880` (`h_BTBeastmaster`): call `Release()` before rewinding the `cTribeUI+0x98` intrusive_ptr vector; `mods/coop/debug.cpp:1128` (`coop.loadhook`): avoid duplicate hook collision with `world.cpp:877`.
6. **[HIGH - LAB REGRESSION `rivals_editor_drama`] `mods/coop/drama.cpp:449-457, 556`:** `BUG-1652` left rival guest Summon Flock members inside Host's native `mPosseMembers` (`added=3`, stealing Host pack slots), and inserting `flock_owners=%zu` into the `drama:` status line broke the status parser (`flock_isolated=-1`, `rivals_blocked=-1`).
7. **[MED - LAB REGRESSION `rivals_tribe_wipe`] `mods/coop/tribe_rivals.cpp:2875`:** `BUG-1684` `wipe_grace` delayed the 5-minute PvP shield (`immune=0s`) even after a confirmed live-combat wipe (`hits=3, live_after=0`). Grace must only apply before a tribe has ever been seen live (`seen_live == 0`), clearing as soon as the tribe is confirmed populated.

## Root cause
ICF symbol aliasing on `0x00BFC730`, wrong city layout offset (`0x3EC` vs `0x450`), missing bounds check before `Civ_GetSwTool`, undersized stack argument to `BT_GoalSlotStart`, and two minor regressions in v0.8.7 drama/wipe logic.

## Fix
Pending.

## Verification
Pending.

## History
- 2026-12-09: opened from post-v0.8.7 Ghidra ABI audit and SPORE-lab `out/lab/20261209-153731`.
