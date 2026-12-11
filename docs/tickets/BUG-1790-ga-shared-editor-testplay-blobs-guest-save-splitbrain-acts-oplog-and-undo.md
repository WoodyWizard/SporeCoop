---
id: BUG-1790
title: "Shared Adventure Editor: Test Play truncates >15KB blobs & cancels followers (GAW-07), Guest Leader Save split-brain (GAW-08), multi-act reconcile/scan (GAW-09), op_log rev hole (GAW-10), terraform snapshot reset (GAW-11), pre-snap xform & native undo (GAW-12)"
status: open
kind: bug
stage: Adventure
reported: 2026-12-11
source: Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (4fa2cad9) (GAW-07, GAW-08, GAW-09, GAW-10, GAW-11, GAW-12)
role: both
versions: 0.8.7.4
fixed_in:
branch: main
commits:
tests:
switch:
signature:
docs:
related:
---

## Report
1. GAW-07 (`adv_editor.cpp:1851,2277,2432`): Test Play clears `g_blob_out_queues` after 16 chunks and sends `session_id=0` cancelling follower `EnterTestPlay`; follower-initiated Test Play skips `BLOB_RESOURCE`.
2. GAW-08 (`adv_editor.cpp:1401,2325`): Guest Leader Save skips `migrate_group`, splitting 3-4p editors.
3. GAW-09 (`adv_editor.cpp:1185,1384`): Pass D creates missing markers in current act instead of `m.act`; `host_ensure_session` stamps `native_current_act()` on all markers.
4. GAW-10 (`adv_editor.cpp:897`, `adv_editor_logic.h:575`): `g_host.state.rev++` outside `op_log` breaks `ops_since` contiguity.
5. GAW-11 (`adv_editor.cpp:969,1329`): `g_terraform_dirty` reset hides planet terrain from late joiners / Test Play returners.
6. GAW-12 (`adv_editor.cpp:1678,1928`): `h_SyncMarkerTransform` commits pre-snap coords; native Undo sends full `BLOB_RESOURCE` even for pure Terraform undo.

## Root cause
Verified directly in SporeCoop HEAD `4fa2cad9` (`v0.8.7.4`) source, design specs (`docs/03-gameplay.md`, `docs/07-modes.md`, `docs/08-ui.md`, `docs/09-coop-design.md`, `docs/11-rivals.md`), GOG 2024 `SporeApp.exe` disassembly, and live `SPORE-lab` run `20261211-002953`.

## Fix
Flush outgoing blobs before Test Play & suppress destructive `session_id=0` reset on `sub_mode==2`; migrate Guest-leader election group on Save; switch edit act in Pass D and read real marker act; clear `op_log` on out-of-band rev bump & check strict contiguity in `ops_since`; send `BLOB_TERRAFORM` on initial peer snapshots when `scenario_loader_ready()`; re-read marker transform after `o_SyncMarkerTransform` and hash `BLOB_RESOURCE` before sending on native Undo.

## Verification
- Unit tests (`make -j$(nproc) all && make -j$(nproc) test`) covering all state/wire/logic fixes under ASan, UBSan, TSan, and fuzz decoders.
- Live multi-instance `SPORE-lab` verification across affected stages.

## History
- 2026-12-11: opened from Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (`4fa2cad9`).
