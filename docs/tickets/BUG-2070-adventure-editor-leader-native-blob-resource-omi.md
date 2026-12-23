---
id: BUG-2070
title: adventure, editor: Leader native BLOB_RESOURCE omits rev bump, Follower CanUndo/CanRedo ignores native_ok, and editor_depth resets hit_radius
status: fixed
kind: desync
stage: Adventure, Editor
reported: 2026-12-23
source: teamwork-audit-0.8.10
role: both
versions: 0.8.10
fixed_in: 0.8.10.1
branch: main
commits: 51e5686e
tests: make test
signature:
docs:
related:
---

## Report
Three editor bugs on v0.8.10: (1) Leader native CommitHistory/Undo/Redo sent BLOB_RESOURCE without bumping g_host.state.rev or sending K_SNAPSHOT (incomplete BUG-2063); (2) Follower h_CanUndo/h_CanRedo ignored native_ok when g_pending_undo_ops was non-empty; (3) editor_depth::refresh_handle() reset g_cur.hit_radius to 14.0f before compute_drag_axis(), hover, and h_OnMouseDown click hit-testing.

## Root cause
Code inspection confirmed missing bump_rev_snapshot_only() on native Leader resource broadcasts, early return ud > pend ignoring native_ok in adv_editor.cpp, and zero-init of g_cur clobbering draw()'s dynamic cube hit radius in editor_depth.cpp.

## Fix
Added broadcast_resource_blob_from_native_edit() and HostEditor::is_stale_resource_blob(); added can_undo_follower()/can_redo_follower() unifying both branches; extracted cube_hit_radius()/cube_ppu()/hit_test_handle() and updated cube metrics in refresh_handle() before drag/hover/click checks.

## Verification
PASS: make test (adv_editor_tests 1149 checks, editor_depth_tests all passed, ASan/UBSan).
no-fail-run: Teamwork audit fixes verified via unit tests and Gate 1/2.

## History
- 2026-12-23: opened and fixed in the post-0.8.10 Teamwork audit pass.
- 2026-12-23: released in 0.8.10.1.
