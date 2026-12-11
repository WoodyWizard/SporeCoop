---
id: BUG-1741
title: "GA Lifecycle & Captains: early-exit leader/job reset & invite banner desync, captain compat/validation/DBPF leak/bake loop/join pacing & own_captain reset, guest-leader snapshot & editor_depth step"
status: fixed
kind: bug
stage: Adventure
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, Late Stages (Civ, Space, Squadron, GA), Wave 1 + Wave 2 Verified)
role: both
versions: 0.8.7.2
fixed_in: 0.8.7.3
branch: main
commits: 3ac8524b, 74d67ba3
tests: make test, adventure_duo, adv_editor
switch:
signature:
docs:
related: BUG-1653, BUG-1669, BUG-1697, BUG-1704
---

## Report
Four verified Galactic Adventures lifecycle, Captains, and editor-helper bugs:
1. **[HIGH - UNPACED SYNCHRONOUS CAPTAIN BUNDLE BURST ON `captain_join`] `mods/coop/creations_captain.cpp:888-898` (`C3-3`):** Called synchronously from `creations::on_player_join(id)`, `captain_join(id)` sends every stored captain bundle in `g_cap_store` (creature + outfit + gear packages) in a single frame with zero `pending_to(id)` congestion pacing.
2. **[MEDIUM - CAPTAIN SYNC COMPAT GATE, UNVALIDATED RELAY, DBPF LEAK, `-1` BAKE SPAM & `own_captain` RESET] `mods/coop/creations_captain.cpp:452-459, 805-811, 822-856, 877-883`, `mods/coop/own_captain.cpp:171-181, 307` (`GA-18`):**
   - `guest_space_captain_tick` (`852`) sends `kKindCaptain` (11) without checking `host_reads()`, breaking `creations 1.1` hosts.
   - `captain_message` (`805-811`) stores untrusted `data` (up to 8 MiB) in `g_cap_store[owner]` and relays to all Guests BEFORE `take_captain` validates `unpack && is_crt && has_model`.
   - `PLAYER_STATE("creations.captains")` (`452-459`) calls `g_copies.erase(id)` without `drop_package(it->second.db)`, leaking mounted DBPFs.
   - `captain_tick` (`878`) checks `cp.bake != 1`, scheduling `bake_task` every `0.5s` forever when `cp.bake == -1`.
   - `own_captain.cpp:307` (`kSessionEnd` -> `put_back`) never resets `g_orig`, `g_orig_read`, `g_adopted`, `g_epoch`, `g_world`, `g_note_world`, or `g_saving`.
3. **[MEDIUM - STALE LEADER/JOB STATE ON EARLY EXIT & QUICK PLAY INVITE BANNER DESYNC] `mods/coop/adventure.cpp:3049-3059, 3836-3856`, `mods/coop/adv_editor.cpp:2335-2338` (`GA-17`):** `adventure.cpp:3853` omits `g_leader_id != kNoLeader` and `adv_editor.cpp:2335` omits `g_ed_leader_id != kNoLeader || !g_native_jobs.empty() || g_blob_assembler.active_streams() > 0`, leaking stale state on early exit. Host exiting an adventure (`3840-3843`) sends `K_HOST_ADV(active=0)` even while Guest 1 is still active in `g_peer_invites`, and Guest 1 exiting does not advance the banner to Guest 2's active invite.
4. **[LOW - GUEST-LEADER `coop.adveditor snapshot` & `editor_depth` FALLBACK DRAG STEP] `mods/coop/adv_editor.cpp:2577-2581`, `mods/coop/editor_depth.cpp:330-336, 385` (`GA-19`):** Elected Guest-leader `coop.adveditor snapshot` omits `K_SNAPSHOT` chunks and `BLOB_TERRAFORM`. In `editor_depth.cpp`, when `world_to_screen(ws)` fails, `axis_dx/dy` falls back to length `0.18f * scale` while `h_OnMouseMove` passes hardcoded `world_step = 0.25f`.

## Root cause
Missing pacing/validation/cleanup guards in Captains and early-exit GA handlers, plus incomplete Guest-leader snapshot and depth-handle step tracking.

## Fix
- Route `captain_join` through a per-peer paced outgoing queue gated on `pending_to(id) < window`.
- Add `if (!host_reads()) return;` in `guest_space_captain_tick`; validate `unpack && is_crt && has_model` before storing/relaying in `captain_message`; call `forget_copy(id)` in `PLAYER_STATE`; check `cp.bake != 1 && cp.bake != -1` in `captain_tick`; reset all session state and `g_saving` in `own_captain` on `kSessionEnd`.
- Add missing early-exit reset conditions in `adventure.cpp:3853` and `adv_editor.cpp:2335`; broadcast the next entry in `g_peer_invites` before sending `active = 0`.
- Broadcast `K_SNAPSHOT` + `BLOB_RESOURCE` + `BLOB_TERRAFORM` for Guest-leader `snapshot`; store `axis_world_step` in `ActiveHandle` and pass it to `drag_delta`.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (adventure_duo (20261210-200837); adv_editor (20261210-201856), 0 faults).
- Unit tests in `tests/adventure_tests.cpp`, `tests/adv_editor_tests.cpp`, and `tests/editor_depth_tests.cpp`; `ratchet_lint` clean; live SPORE-lab `mixed` compat + GA captain/invite smoke tests.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
