---
id: BUG-2130
title: Net: first player pose can be sent ahead of the welcome message
status: fixed
kind: bug
stage: All
reported: 2026-12-27
source: Local follow-up review and isolated regression checks
role: guest
versions: 0.8.14 (main at 99cfca9b)
fixed_in: 0.8.15
branch: fix/coop-quality
commits: 54533748
tests: tests/net_tests.cpp, cell_coop, cell_reload_join, rejoin_loop, party_rejoin_net, ui
switch: none (net::Session WELCOME range tracking and initial-pose ordering invariant; no runtime disable switch)
signature:
docs:
related: BUG-1801
---

## Report
A guest can miss the first pose when the host accepts a join on a position update frame. Subsequent updates are unaffected.

## Root cause
The frame now queues the unreliable position before flushing (coop.cpp:1401-1426). The builder orders it ahead of the reliable WELCOME (net/connection.cpp:193-218). The receiver correctly discards state before WELCOME at net/session.cpp:1095-1097.

## Fix
Tracked the reliable sequence range `[welcome_lo, welcome_hi)` occupied by `MSG_WELCOME` (including fragments) on `net::Peer`, packed reliable messages first while `welcome_pending` is set, and held only the freshest initial `MSG_PLAYER_STATE` on the host until `conn.rel_acked(welcome_lo, welcome_hi)` confirms WELCOME delivery (with prompt client ACK via `Connection::ack_now()` on `MSG_WELCOME`). Preserves the BUG-1801 pre-WELCOME receive filter and 0 ms extra frame age for established peers at 16/33/66 ms.

## Verification
- Unit FAIL-before: reproduced in `tests/net_tests.cpp` (`test_bug2130_initial_pose_after_welcome`) and `perf-welcome.cpp`: HELLO + 1 pose in the same split frame delivered 0 poses within 48 ms on baseline.
- Unit PASS-after (ASan+UBSan): verified PASS on single-packet WELCOME (1 pose within 48 ms, `perf-welcome.cpp` `split=1 warm=0` -> `states_48ms=1` and `split=1 warm=1` -> `states_0ms=1`), freshest-pose replacement, fragmented WELCOME (> `kMaxSingle`), first-packet loss, fragment reordering with pre-WELCOME BUG-1801 filter check, peer removal + immediate slot-reusing rejoin, mixed established + joining peers, 0 ms extra frame age at 16/33/66 ms, and 65,536 sequence wrap (`test_seq_wrap_rtt_stability`).
- Live lab PASS:
  - `out/lab/20261228-014250`: `cell_coop`, `cell_reload_join`, `rejoin_loop`, `party_rejoin_net`, `civ_other_world_slowjoin`, `tribe_coop`, `adventure_save`, and `ui` PASSED.

## History
- 2026-12-27: Opened during follow-up review of main at 99cfca9b. No live gameplay verification or fix yet.
- 2026-12-28: Implemented WELCOME range tracking and initial-pose hold/release on `cq/w1-net-sched` (`54533748`); verified FAIL->PASS under ASan+UBSan.
- 2026-12-28: Closed as `fixed` (`unreleased`) on `fix/coop-quality` after live lab PASS (`out/lab/20261228-014250`).
- 2026-12-28: released in 0.8.15.
