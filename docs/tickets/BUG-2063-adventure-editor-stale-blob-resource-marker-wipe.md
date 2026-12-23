---
id: BUG-2063
title: adventure, editor: stale BLOB_RESOURCE marker wipe, OP_ADD/DELETE_ACT marker shift, concurrent blob races, and Undo/Redo GD-50 bugs
status: fixed
kind: desync
stage: Adventure, Editor
reported: 2026-12-22
source: internal-audit-0.8.10
role: both
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: 8c8d3045
tests: make test
signature:
docs:
related:
---

## Report
Stale follower BLOB_RESOURCE replaced g_host.state.markers wiping concurrent leader edits; OP_DELETE_ACT and mid-list OP_ADD_ACT failed to shift m.act on subsequent markers; Guest-Leader blob queue priority inversion, per-actor_id assembler tracking, T1/T2 echo desync, and lost g_deferred_blobs in h_SwitchToPlayMode caused editor divergence; GD-50 StartHistory..CommitHistory race, optimistic follower consume_undo, and empty-stack Undo deadlock broke Undo/Redo; K_HELLO_SYNC ran inside Present().

## Root cause
Code inspection of adv_editor.cpp and adv_editor_logic.h confirmed all marker, blob ordering, playtest-flush, and UndoRouter flaws.

## Fix
Added wire-compatible optional base_rev to adv_editor_ext::BlobChunk and reconciled snapshots without overwriting leader markers; shifted m.act on mid-list OP_ADD_ACT and OP_DELETE_ACT; ordered outgoing blob drains by ascending blob_id, keyed MultiBlobAssembler by wire sender, fixed T1/T2 rebroadcast/CRC echo, and flushed g_deferred_blobs in h_SwitchToPlayMode; hooked ScenarioData_StartHistory for GD-50 barriers, removed optimistic follower consume_undo, fixed empty-stack peek_undo, and deferred K_HELLO_SYNC out of Present().

## Verification
PASS: make test (adv_editor_tests including act shifting, GD-50 StartHistory, empty-stack undo, and BlobChunk base_rev tests, ASan/UBSan).
no-fail-run: audit fix verified via unit tests.

## History
- 2026-12-22: opened and fixed in the pre-0.8.10 full codebase audit pass.
- 2026-12-22: released in 0.8.10.
