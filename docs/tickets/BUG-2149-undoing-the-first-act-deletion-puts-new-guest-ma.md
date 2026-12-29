---
id: BUG-2149
title: Undoing the first act deletion puts new guest markers in the restored act
status: open
kind: bug
stage: Adventure
reported: 2026-12-29
source: Local follow-up review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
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
Open. For markers absent from the saved UID list, map their pre-undo act through the original deletion index
exactly once. Keep the saved mapping for earlier UIDs. Exercise the first, middle and last indices and check the
published snapshot as well as the authoritative draft.

## Verification
An isolated C++ probe ran HostEditor::apply_op, can_restore_act, bump_rev_snapshot_only(false),
build_snapshot_chunks and GuestEditor::on_snapshot_chunk on the production header. An opaque non-empty blob
stood in for native serialization. Deleting index 0 with two markers in surviving original act 1 yielded [1, 0]
on both roles after Undo, expected [1, 1]. Deleting 0 with surviving act 2, deleting 1 with surviving act 2, and
deleting 2 with surviving act 1 all preserved the correct pair. Native rendering and file persistence remain
untested.

## History
- 2026-12-29: Opened during the follow-up review of main at c4c41e0d.
