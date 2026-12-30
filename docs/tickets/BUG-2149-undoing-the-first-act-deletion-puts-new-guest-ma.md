---
id: BUG-2149
title: Undoing the first act deletion puts new guest markers in the restored act
status: fixed
kind: bug
stage: Adventure
reported: 2026-12-29
source: Local follow-up review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l5a-edit
commits: 1b83ce28
tests: tests/adv_editor_tests.cpp
signature:
docs:
related: BUG-1816, BUG-2063
---

## Report
Use a three-act draft with an existing marker in the second act. As editor leader delete the first act (index
0). As a follower place a second marker of the same class in the now-first surviving act. Undo the deletion as
leader. The original marker returns to act index 1, but the new one is assigned to restored act index 0. The
leader publishes that split in the next full snapshot.

## Root cause
In mods/coop/adv_editor_logic.h:1701-1715 the inverse of deleting index 0 is an OP_ADD_ACT at index 1. The
normal insertion at lines 274-287 only shifts markers from index 1 up. The special recovery at 1857-1867
corrects the bindings of UIDs present before deletion. A later create at compacted index 0 is in neither group.
The command path accepts deletion of index 0 (mods/coop/adv_editor.cpp:4872-4895), and the resource restore
keeps authoritative markers by default (1364-1366, 1445-1481, 1507-1510, 2388-2391).

## Fix
Added `map_act_across_restored_delete(pre_undo_act, deleted_act_index, restored_num_acts)` in
`mods/coop/adv_editor_logic.h`. In `HostEditor::apply_undo_redo()`, when undoing `OP_DELETE_ACT` with a valid
`DeletedActSnapshot`, capture every live marker's pre-undo act before `apply_concrete_op()` mutates marker
indices, then map all markers once from their pre-undo act across `deleted_act.act_index` and restore earlier
UIDs from `deleted_act.marker_acts`. Post-delete markers created on compacted survivors shift once without
double-shifting on middle/last deletions, and pre-delete markers keep their exact saved act bindings.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan (`tests/adv_editor_tests.cpp`) and the review C++ probe `act_restore.py` on `mods/coop/adv_editor_logic.h`; live Wine lab (`adv_editor`, `adventure_save`) queued for integration pass.
switch: none (authoritative Undo act-mapping invariant fix for `OP_DELETE_ACT` restoration)
- Pre-fix FAIL (ASan+UBSan `build/host/asan-ubsan/adv_editor_tests` `test_bug2149_undo_delete_act_maps_new_markers`): 18 failures across deleting first act (0) on 3-act, 2-act, multi-chunk (>16 markers), and Redo/Undo cycles where post-delete markers on compacted act 0 remained at restored act 0 instead of 1 in `host.state.markers`, published `build_snapshot_chunks()`, and `GuestEditor::on_snapshot_chunk()`. Middle (act 1 on 3-act/4-act) and last (act 2) controls passed.
- Post-fix PASS (`1b83ce28`, ASan+UBSan `build/host/asan-ubsan/adv_editor_tests`): `adv_editor_tests: 1864 checks, 0 failed`, covering first (0), middle (1 on 3-act and 4-act with deleted pre-existing marker), and last (2) act deletions, multi-chunk snapshots (>16 markers), Redo/Undo cycles, and full parity across `HostEditor`, published snapshot chunks, and `GuestEditor`. Review probe `act_restore.py` now reports `after_undo_old=1 new=1 snapshot_old=1 snapshot_new=1 expected_both=1` for `delete=0 surviving_act=1` as well as all control cases.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `adventure_tests`, `ratchet_lint.py`, `re_lint.py`, `docs_lint.py`, `labimpact.py --check`, `refactor_oracle.py --verify`, and `tickets.py check`.

## History
- 2026-12-29: Opened during the follow-up review of main at c4c41e0d.
- 2026-12-30: Fixed in 1b83ce28 on fix/l5a-edit; verified with ASan+UBSan unit tests, review act_restore probe, Windows cross-build, and repo lints.
- 2026-12-30: released in 0.8.16.
