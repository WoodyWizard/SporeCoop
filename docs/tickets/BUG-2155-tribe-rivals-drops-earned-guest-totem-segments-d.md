---
id: BUG-2155
title: Tribe Rivals drops earned guest totem segments during a pending save
status: fixed
kind: desync
stage: Tribe
reported: 2026-12-29
source: Local review of Tribe Rivals
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l7-claim
commits: 61351d93
tests: tests/tribe_rivals_tests.cpp
switch: none (pending guest totem segment save-activity deferral, stale-target validation, and 5-segment cap invariant; no runtime disable switch)
signature:
docs:
related: BUG-1587, BUG-2040, BUG-2090
---

## Report
A guest earns a new NPC alliance in Tribe Rivals. If the host has a save in progress at the deferred visual update, the relation still counts but its totem segment can be omitted permanently.

## Root cause
mods/coop/tribe_rivals.cpp:4752-4770 updates the tracked relation and queues a segment only at the transition into Allied. The deferred task at 1181-1194 clears all pending segments when world::save_busy() is true. That status is temporary (world.cpp:1104-1111). Later evaluations see an unchanged alliance and never schedule a replacement. The planner snapshots copy existing segments (tribe_buildings.cpp:1545-1559), so an absent host segment cannot be recovered by that path. A conquest also uses this queue at tribe_rivals.cpp:1764.

## Fix
Preserved pending guest totem segments across temporary save/cinematic windows and added full drain-time validation and cap enforcement across `mods/coop/tribe_rivals_logic.h` and `mods/coop/tribe_rivals.cpp`:
- Added portable decision and validation helpers in `mods/coop/tribe_rivals_logic.h`: `decide_guest_totem_flush` (separates permanent abort on inactive/non-host/wrong-stage from temporary `DeferKeep` during `save_busy` or `cinematic_playing`), `validate_pending_guest_totem`, and `kMaxGuestTotemSegments = 5`.
- Expanded `PendingGuestTotem` in `mods/coop/tribe_rivals.cpp` to capture `owner_key`, `world_id`, `stage_epoch`, `npc_pol`, and the guest tribe's `game::LiveRef` alongside the NPC `game::LiveRef`, coalescing duplicate `(pid, owner_key, npc_pol, conquered)` entries.
- Updated `flush_guest_totems_task` to keep `g_pending_guest_totems` intact during temporary `world::save_busy()` / `world::cinematic_playing()` without recursively re-posting `run_outside_frame`, and added `schedule_guest_totems_flush_if_ready()` called from `tick()` on a later safe settled frame once saving ends.
- Added `read_totem_segment_budget` and enforced the 5-segment / slot-vector cap both during drain validation and inside `host_add_guest_totem_segment` before calling `a_TotemAddSeg_riv`.
- Added `drop_pending_guest_totems(pid)` called from `clear_slot_activity(pid)` (on player leave and slot reuse) and cleared `g_pending_guest_totems` in `reset_live_pointers_for_editor()`.

## Verification
- Pre-fix FAIL (`e216258e` + test harness exposure, ASan+UBSan):
  - `tests/tribe_rivals_tests.cpp` (`test_tribe_rivals_guest_totem_save_deferral_bug2155`): `11 FAILED` against unmodified production `flush_guest_totems_task`/`queue_guest_totem_segment`. Running the deferred callback during `world::save_busy()` dropped pending alliance and conquest segments permanently (0 totem calls after saving ended), and cap/stale-owner checks were absent.
- Post-fix PASS (`61351d93`, ASan+UBSan): `tribe_rivals_tests: all passed` and `store_tests: all passed`, verifying:
  - Same alliance outside saving vs during `save_busy` (both pre-queued before save and queued during save, for both alliance and conquest, and with duplicate enqueue coalescing and temporary cinematic deferral): 0 recursive task reposts while busy and exactly 1 totem segment added on resume, 0 on subsequent ticks.
  - Stale work dropped cleanly: departed player (`drop_pending_guest_totems` drops only the leaving slot while keeping another guest's pending segment), same-slot reuse by another owner/village, replaced/expired/pol-mismatched/taken-over NPC, world switch, stage epoch change, and leaving Tribe Rivals.
  - Totem cap enforced: guest at 4/5 with 3 pending segments receives at most 1 (reaching 5/5); guest already at 5/5 receives 0.
- Build and static checks: `make -j$(nproc)` (0 warnings under `-Werror`), `python3 tools/ratchet_lint.py` (0 problems), `python3 tools/re_lint.py` (0 problems), `python3 tools/docs_lint.py` (0 problems), `python3 tools/labimpact.py --check` (0 unclassified), `python3 tools/refactor_oracle.py --verify` (PASS), `python3 tools/tickets.py check` (0 problems).
- switch: none (pending guest totem segment save-activity deferral, stale-target validation, and 5-segment cap invariant; no runtime disable switch)
- no-fail-run: live Wine lab controls (`tribe_conquest_guest`, `tribe_away_conquest`, `rivals_tribe`) pending; pre-fix FAIL and post-fix PASS proved via native ASan+UBSan unit tests exercising production `tribe_rivals.cpp` `queue_guest_totem_segment`/`flush_guest_totems_task`/`schedule_guest_totems_flush_if_ready`/`drop_pending_guest_totems` and `tribe_rivals_logic.h`.

## History
- 2026-12-29: Opened from the review of c4c41e0d with isolated controls.
- 2026-12-30: Fixed in 61351d93 on fix/l7-claim; verified pre-fix FAIL -> post-fix PASS in `tests/tribe_rivals_tests.cpp` (ASan+UBSan) and Windows cross-build.
- 2026-12-30: released in 0.8.16.
