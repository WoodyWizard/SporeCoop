---
id: BUG-1739
title: "Shared Adventure Editor: Save/Save-As split-brain, rebind_markers_after_reload UID/act corruption, late-join missing BLOB_TERRAFORM, terraform Undo broken, K_ED_LEADER stale bindings"
status: fixed
kind: bug
stage: Adventure
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, Late Stages (Civ, Space, Squadron, GA), Wave 1 + Wave 2 Verified)
role: both
versions: 0.8.7.2
fixed_in: 0.8.7.3
branch: main
commits: 3ac8524b, 017e5ed4
tests: make test, adventure_duo, adv_editor
switch:
signature:
docs:
related: BUG-1653, BUG-1671, BUG-1696, BUG-1697
---

## Report
Five verified Shared Adventure Editor synchronization, undo, and leadership bugs:
1. **[HIGH - DETERMINISTIC SPLIT-BRAIN ON HOST SAVE / SAVE-AS] `mods/coop/adv_editor.cpp:2225-2255, 2345-2366` (`GA-04`):** When Host saves an unsaved shared draft (`0xED000001` -> `real_dk`), `tick()` (`2350-2357`) removes Host from `0xED000001` and broadcasts `K_ED_LEADER{0xED000001, leader_id = 1}` to Guest 1. Guest 1 matches raw `current_draft_key()` (`2229`), elects itself as a second independent leader, and keeps sending raw `dk` (not `effective_draft_key(dk)`) in `K_ED_PRESENCE` (`2363`), permanently splitting the session.
2. **[HIGH - `rebind_markers_after_reload` DIVERGENT UIDS & CLOBBERED `act`] `mods/coop/adv_editor.cpp:731-783` (`GA-05`):** On every `ApplyResourceBlob`, unmatched/new markers receive locally synthesized UIDs starting from `g_host.next_uid` on Leader vs `max(markers) + 1` on Follower (diverging after any prior delete, breaking subsequent transforms/deletes/leases). Line `771` also overwrites every marker's `r.act` with `native_current_act()`, corrupting multi-act marker assignments.
3. **[HIGH - LATE-JOINERS NEVER RECEIVE TERRAIN/SKY/FLORA/MUSIC] `mods/coop/adv_editor.cpp:890-917` (`GA-06`):** `send_snapshot_to_peer` sends `K_SNAPSHOT` and `BLOB_RESOURCE` only, omitting `serialize_terraform_props` / `BLOB_TERRAFORM`. Late-joining or rejoining peers see default terrain, paint, atmosphere, water, flora, and music.
4. **[HIGH - `h_TerraformCommitHistory` BREAKS CTRL+Z UNDO FOR ALL TERRAFORM EDITS] `mods/coop/adv_editor.cpp:1739-1748, 1775-1840`, `mods/coop/adv_editor_logic.h:348-368` (`GA-07`):** `objdump` proves `ScenarioTerraform_CommitHistory` (`0x00F34400`) writes directly to `cScenarioEditHistory` without calling `ScenarioData_CommitHistory`. `h_TerraformCommitHistory` never pushes `UndoRoute::Native` onto `g_undo_router`, so after any synced marker edit, Ctrl+Z undoes the old marker instead of the terrain stroke (or greys out Undo completely when `shared_undo_depth == 0`).
5. **[HIGH - `K_ED_LEADER` ROLE SWITCH LEAKS STALE BINDINGS & NATIVE JOBS] `mods/coop/adv_editor.cpp:2225-2255` (`GA-12`):** Switching leader roles resets only `g_host`, `g_guest`, and `g_blob_assembler`, leaking `g_uid_to_slot`, `g_slot_to_uid`, `g_pending_local_creates`, `g_pending_undo_ops`, `g_dirty_xforms`, `g_drag_leases`, `g_undo_router`, and `g_native_jobs` from the old session.

## Root cause
Draft-key migration gap in `PeerElection`, local UID synthesis on resource reload, missing `BLOB_TERRAFORM` in late-join snapshots, missing `UndoRouter` notification for terraform commits, and partial reset on leader transition.

## Fix
- Use `g_guest.effective_draft_key(dk)` in Guest `K_ED_PRESENCE` and `K_ED_LEADER`; on Host Save/Save-As, migrate all members of `prev_k` in `g_ed_election` to `ek` alongside `broadcast_session_reset`.
- After Leader applies `BLOB_RESOURCE`, broadcast authoritative `K_SNAPSHOT` (or bump `session_id`) instead of independent local UID synthesis, and preserve existing `m.act` when rebinding matched markers.
- Send `BLOB_TERRAFORM` in `send_snapshot_to_peer` when `g_editor_full_fix` is active.
- Add `UndoRouter::on_native_commit()` and call it from `h_TerraformCommitHistory`.
- Factor out `clear_local_editor_bindings()` (all 8 containers + `g_native_jobs`) and call it on every `K_ED_LEADER` role switch.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (adventure_duo (20261210-200837); adv_editor (20261210-201856), 0 faults).
- Unit tests in `tests/adv_editor_tests.cpp` for `UndoRouter::on_native_commit`, Save/Save-As draft-key migration, and leader-handoff binding cleanup.
- Live SPORE-lab Shared Adventure Editor test (Save draft mid-session, late-join after terraform, Ctrl+Z terrain undo).

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
