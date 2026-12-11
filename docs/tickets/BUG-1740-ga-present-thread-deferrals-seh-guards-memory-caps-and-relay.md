---
id: BUG-1740
title: "GA Hardening: Present-thread deferrals, manual SEH guard toggles, unbounded journal/editor maps & MultiBlobAssembler replay, K_RELAY/K_ED_RELAY membership & fx_mirror 16-bit serial, blob chunk pacing"
status: fixed
kind: bug
stage: Adventure
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, Late Stages (Civ, Space, Squadron, GA), Wave 1 + Wave 2 Verified)
role: both
versions: 0.8.7.2
fixed_in: 0.8.7.3
branch: main
commits: 3ac8524b
tests: make test, adventure_duo, adv_editor
switch:
signature:
docs:
related: BUG-1697, BUG-1699, BUG-1700, BUG-1702, BUG-1704
---

## Report
Five verified Galactic Adventures thread-safety, SEH, wire-cap, relay, and pacing bugs:
1. **[HIGH - HEAVY SIMULATION/SPAWN/EXPLOSION/UTFWIN CALLS INSIDE `Present`] `mods/coop/adventure.cpp:886, 903, 1878, 2074-2330, 2802-2806, 2924, 3014-3025, 3169, 3187-3190, 3260, 3280` (`GA-03`):** `CreateObjectInstance`, `ScenarioObject_ActSetup`, `destroy_creature`, `o_PowerupExplode`, `a_OpenGate`, `o_DestroyCollectedItem`, `destroy_instance`, `a_HoldObject`, `a_DropItem`, `o_ReactToPowerup`, `o_CreditGoal`/`o_UncreditGoal`, `o_SetState(5/6)`, `kill_building_by_id`, and `o_PosseAddMember`/`a_OnAlly`/`a_OnBefriend`/`o_OnLoseAlly` run synchronously inside `Present` (`SK_EV_FRAME`).
2. **[HIGH - NON-RAII MANUAL GUARD TOGGLES CAN PERMANENTLY LATCH SYNC OFF ON SEH] `mods/coop/adventure.cpp:1687-1689, 2865-2868, 4121-4125`, `mods/coop/adv_editor.cpp:1141+, 1452+, 1820-1825, 1880-1885, 2662+` (`GA-09`):** Manual toggles of `g_in_set_act`, `g_in_damage_mirror`, `g_adv_applying`, `g_applying`, and `g_in_create_depth` stay permanently latched after any Win32 SEH unwind, disabling goal/damage/editor hooks for the rest of the session.
3. **[MEDIUM - UNBOUNDED MAPS & STALE SINGLE-CHUNK REPLAY IN `MultiBlobAssembler`] `mods/coop/adventure_logic.h:428, 525-560, 645-653, 1722-1760, 1823-1849`, `mods/coop/adv_editor_logic.h:929-931, 947-954` (`GA-13`):** `GuestJournal::pending`, `GuestEditor::pending_ops`, and `HostJournal::entries` are unbounded (plus `commit_goal_delta` does not cap positive deltas by `g.required`); `on_snapshot_chunk` skips `m.uid != 0` and `kMaxMarkers` checks; `MultiBlobAssembler::push` erases the stream on completion (allowing a delayed single-chunk blob with lower `blob_id` to overwrite newer state) and `BlobAssembler::push` allows cumulative bytes `> expected_bytes`.
4. **[MEDIUM - UNCHECKED `K_RELAY`/`K_ED_RELAY` UNICAST TARGETS & `fx_mirror` 16-BIT SERIAL MISMATCH] `mods/coop/adventure.cpp:2064, 3531-3545, 3577-3596`, `mods/coop/adv_editor.cpp:2260-2275` (`GA-14`):** Host unicast `K_RELAY` and `K_ED_RELAY` forward to any `env.target_peer` without verifying membership in the sender's election group. On Leader, `fx_mirror(uint16_t id)` (`3595`) calls `find_creature_for_fx((uint32_t)id, -1)`, comparing full 32-bit `ser == id` and always returning `nullptr` when `ser >= 0x10000`.
5. **[MEDIUM - UNPACED SYNCHRONOUS `K_ED_BLOB_CHUNK` BURST] `mods/coop/adv_editor.cpp:714-729` (`C3-5`):** `send_blob()` transmits all chunks of `BLOB_RESOURCE`/`BLOB_TERRAFORM` synchronously in one reliable loop with no `pending_to(peer)` pacing.

## Root cause
`BUG-1700`/`BUG-1702`/`BUG-1704` hardening passes did not yet cover GA Play and Shared Editor runtime paths.

## Fix
- Route GA Play native mutations through a bounded `H->run_outside_frame` job deque tagged with `run_id` and guarded by `in_scenario()` + `LiveRef`.
- Replace all manual guard toggles in `adventure.cpp` and `adv_editor.cpp` with `callguard::Hold`/`callguard::Depth` + top-of-tick sanity resets.
- Cap `pending` (512), `pending_ops` (512), and `entries` (4096); enforce `m.uid != 0 && markers.size() < kMaxMarkers`; retain `last_completed_blob_id` in `MultiBlobAssembler` and verify cumulative bytes `<= expected_bytes`.
- Verify `env.target_peer` belongs to sender's election group in `K_RELAY`/`K_ED_RELAY`; match `(uint16_t)(ser & 0xFFFFu) == id` in `fx_mirror`.
- Drain outgoing `K_ED_BLOB_CHUNK` packets through a per-peer paced queue in `adv_editor::tick()`, superseding stale queued chunks of the same `blob_kind`.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (adventure_duo (20261210-200837); adv_editor (20261210-201856), 0 faults).
- Unit tests in `tests/adventure_tests.cpp`, `tests/adv_editor_tests.cpp`, and `tests/fuzz_decoders.cpp` (`unit-fuzz`, `test-asan`, `test-tsan`).

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
