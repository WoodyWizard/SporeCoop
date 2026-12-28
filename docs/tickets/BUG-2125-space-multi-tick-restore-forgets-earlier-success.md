---
id: BUG-2125
title: Space: multi-tick restore forgets earlier successes and failures
status: fixed
kind: bug
stage: Space
reported: 2026-12-27
source: Local follow-up review and isolated regression checks
role: guest
versions: 0.8.14 (main at 99cfca9b)
fixed_in: 0.8.15
branch: fix/coop-quality
commits: 01a9538c
tests: tests/space_tests.cpp, space_colony_rejoin, space_colony_crash, space_editor_colonies, space_kept_own_save, space_session
switch: none (portable spacelogic::GuestRestoreState resumable batch state machine; no runtime disable switch)
signature:
docs:
related: BUG-1151, BUG-1578
---

## Report
A restore split by a temporary wait can omit earlier failures from its final reply. Retrying the first batch can also run previously completed colony operations again.

## Root cause
The restore task recreates the failed list on every invocation and clears g_restored_in_epoch until completion (space_map.cpp:1106-1109). Only the waiting subset survives to the next pass. Lines 1137-1147 send the last pass of failures.

## Fix
Implemented on `cq/w2-space-b` (`01a9538c`) and integrated onto `fix/coop-quality`:
- Added portable `spacelogic::RestoreBatchKey` and `spacelogic::GuestRestoreState` in `mods/coop/space_logic.h` and wired `mods/coop/space_map.cpp` (`flush_kept_restore_task`, `on_kept`, `kept_tick`, `roster_end`) to use it.
- Preserves immutable batch input (`input_planets` / `input_set`), remaining `waiting` IDs, `colonized_wait_cities` (so city-apply waits never re-run `colonize_own`), `completed_ok` IDs, and accumulated permanent `failed` IDs across multi-tick retries; retry ticks execute ONLY `waiting` IDs.
- Suppresses duplicate `K_KEPT` packets while a batch is active (`SuppressActiveDup`), rejects conflicting batches while busy (`RejectDifferentBusy`), and caches completed batch replies (bounded to `kMaxReplyHistory = 16`) so replayed completed batches return the exact accumulated failure list (`ReturnCachedReply`) with zero colony/city replays.
- Invalidates active task, handled sets, and reply history on epoch, slot, owner, or session changes while preserving pre-load queued tasks across the initial `0 -> host_epoch` bind.

## Verification
- Baseline FAIL reproduced at `99cfca9b` / `91e4b347` (`out/review-main-99cfca9b/checks/batches.cpp`): a 200-ID batch with planet 20 failing and planet 10 waiting sent 0 failures on completion and tracked only 1/200 IDs; replaying batch 1 during a 201-ID restore ran 401 colony calls instead of 201.
- Unit PASS-after (ASan+UBSan): `tests/space_tests.cpp` verifies 200-ID batch with 20 failed + 10 waiting -> complete 10 -> all 20 failures reported in final and cached duplicate replies (210 attempts, 180 distinct effects), wait alone (200/200 tracked), duplicate suppression while active, replay of batch 1 during batch 2 of a 201-ID transfer (201 distinct effects), city-apply wait without re-colonizing, bounded reply history (16), and invalidation on epoch/owner/slot/session change.
- Live lab PASS:
  - `out/lab/20261228-014250`: `space_colony_rejoin` and `space_colony_crash` PASSED.
  - `out/lab/20261228-021924`: `space_editor_colonies`, `space_kept_own_save`, and `space_session` PASSED.
- Note: the synthetic 200-ID wait-plus-20-failure accumulation and batch-1 replay scenarios are verified deterministically in `tests/space_tests.cpp`; live lab runs verify live multi-tick guest colony restore without replay or faults.

## History
- 2026-12-27: Opened during follow-up review of main at 99cfca9b. No live gameplay verification or fix yet.
- 2026-12-28: Implemented B3 resumable `GuestRestoreState` in `space_logic.h` and `space_map.cpp` on `cq/w2-space-b` (`01a9538c`); unit tests and Windows build pass.
- 2026-12-28: Closed as `fixed` (`unreleased`) on `fix/coop-quality` after live lab PASS (`out/lab/20261228-014250`, `out/lab/20261228-021924`).
- 2026-12-28: released in 0.8.15.
