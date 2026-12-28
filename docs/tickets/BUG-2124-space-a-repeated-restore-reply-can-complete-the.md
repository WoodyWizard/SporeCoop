---
id: BUG-2124
title: Space: a repeated restore reply can complete the next batch early
status: fixed
kind: bug
stage: Space
reported: 2026-12-27
source: Local follow-up review and isolated regression checks
role: host
versions: 0.8.14 (main at 99cfca9b)
fixed_in: 0.8.15
branch: fix/coop-quality
commits: a22d4c09 e2f87a22
tests: tests/space_tests.cpp, tests/wire_tests.cpp, tests/wire_golden_tests.cpp, tests/validate_tests.cpp, space_colony_rejoin, space_colony_crash, space_editor_colonies, space_kept_own_save, space_session
switch: none (space 1.14 wire correlation tag and spacelogic::HostKeptTransfer protocol invariant; no runtime disable switch)
signature:
docs: docs/04-netcode.md
related: BUG-1132, BUG-1578, BUG-2125, BUG-2126
---

## Report
The host can save a partial roster as complete while the guest is still restoring the last colony. A later full roster repairs it if the session continues.

## Root cause
KeptDone has no batch identifier. At space_map.cpp:1283 the host calls done with serial checking disabled. The guest acknowledges a retried completed batch at lines 1317-1323. After the original reply has started batch two, the duplicate is interpreted as a reply to batch two.

## Fix
Added an optional 11-byte correlation tag suffix (`magic=0x544B`, `ver=1`, `transfer_id`, `batch_index`, `total_batches`) to `wire::space_map::Kept` and `wire::space_map::KeptDone` under `space 1.14` (`mods/coop/wire/space_map.h`, `mods/coop/net/messages.def`, `mods/coop/net/messages.lock`), keeping legacy `<= 1.13` wire bytes identical when untagged. Added `spacelogic::HostKeptTransfer` (`mods/coop/space_logic.h`) and wired it in `mods/coop/space_map.cpp` (with own-save join `K_KEPT` delivery fix `e2f87a22`) so each host restore transfer is scoped to `(peer_id, session_gen, epoch, slot_key, immutable_roster)`, retries change only send time and retry count, replies are validated against exact `(transfer_id, batch_index, total_batches)` and current-batch failure IDs before advancing, and the previous complete roster stays protected until the final matching batch confirms (including across disconnect or retry timeout).

## Verification
FAIL -> PASS via native ASan+UBSan unit tests (`make unit-cpp unit-net unit-fuzz`) and live lab runs:
- Pre-fix baseline (`checks/batches.cpp`): restoring 201 planets with batch-0 finishing at 9.95 s, host retry at 10.01 s, and planet 201 waiting persisted 200 IDs on the next roster and save.
- Post-fix (`tests/space_tests.cpp`): exact 201-planet retry-race simulation rejects the duplicate batch-0 `KeptDone` (`DoneOutcome::Ignored`), blocks the 200-ID partial roster, preserves all 201 IDs and 201 city layouts across save/reload before planet 201 finishes, and completes with 201 IDs and 201 distinct guest effects once planet 201 finishes.
- Additional coverage in `tests/space_tests.cpp`, `tests/wire_tests.cpp`, `tests/wire_golden_tests.cpp`, and `tests/validate_tests.cpp`: wrong `transfer_id`/`batch_index`/`total_batches`, out-of-batch or duplicate failure IDs, wrong peer/session/epoch/slot, disconnect during retry, timeout retention, and tagged/untagged wire golden bytes + truncated/malformed tail rejection.
- Live lab PASS:
  - `out/lab/20261228-014250`: `space_colony_rejoin`, `space_colony_crash`, `space_kept_key`, `space_load_follow`, and `space_session_npc` PASSED.
  - `out/lab/20261228-021924`: `space_editor_colonies`, `space_kept_own_save`, and `space_session` PASSED.
- Note: the synthetic 201-planet 9.95 s / 10.01 s retry-race timing window is exercised deterministically in `tests/space_tests.cpp`; live lab runs verify live `space 1.14` restore handshakes and save persistence.

## History
- 2026-12-27: Opened during follow-up review of main at 99cfca9b. No live gameplay verification or fix yet.
- 2026-12-28: Implemented `space 1.14` tagged restore correlation and `spacelogic::HostKeptTransfer` on branch `cq/w2-space-b` (`a22d4c09`, follow-up `e2f87a22`) with unit and wire regression tests.
- 2026-12-28: Closed as `fixed` (`unreleased`) on `fix/coop-quality` after live lab PASS (`out/lab/20261228-014250`, `out/lab/20261228-021924`).
- 2026-12-28: released in 0.8.15.
