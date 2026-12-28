---
id: BUG-2129
title: Cell: continuous snapshots can stall chat and reliable game updates
status: fixed
kind: desync
stage: Cell
reported: 2026-12-27
source: Local follow-up review and isolated regression checks
role: both
versions: 0.8.14 (main at 99cfca9b)
fixed_in: 0.8.15
branch: fix/coop-quality
commits: 9441c968
tests: tests/sim_chaos_tests.cpp, chat_long, cell_coop, cell_slow_link, cell_reload_join
switch: none (net::Connection/Session reliable-first slot scheduling invariant; no runtime disable switch)
signature:
docs:
related: BUG-1309, BUG-0034
---

## Report
At low frame rates in a dense scene the reliable queue can stop making progress while positions and cell snapshots continue. The test observed a delay, not permanent packet loss.

## Root cause
At RTT above 40 ms the regular send budget in net/session.cpp:1386-1389 is 42 packets. The packet builder in net/connection.cpp:193-218 packs unreliable data first. A reliable head that cannot fit the remaining space waits behind repeated full chunks. The extra burst ends once the unreliable queue clears. This can also happen with the previous frame order when snapshots are already queued.

## Fix
Added an optional `reliable_first` flag to `net::Connection::build_packet()` (falling back to ordinary unreliable-first packing when no reliable message is due) and reserved packet index 1 inside the normal burst in `net::Session::flush()` after the first pose packet. Preserves 42/128 burst selection, up to 64 additional unreliable packets, 1,200-byte MTU, `kRelWindow`, prompt ACKs, and retry timers without adding a second flush or dropping snapshots.

## Verification
- Unit FAIL-before: reproduced in `tests/sim_chaos_tests.cpp` (`test_bug2129_cell_snapshot_reliable_progress`) using real frame order `update_receive -> stage enqueue -> send_state -> flush_now` at 125 ms/frame for 10 s: on baseline, all 7 reliable messages (300B UTF-8 host chat, short chat, and 5 `MSG_CELL_FOOD`) stalled during streaming across 588 & 900 cells (2p & 4p) and sustained traffic (40 extra reliable messages).
- Unit PASS-after (ASan+UBSan): all 7 arrive once each during streaming with max latency 125 ms, preserving 5,200 chunks and 80 poses per guest in the 900-cell baseline, plus controls (240B chat, 250 cells, 66 ms frames), sustained traffic (40/40), 3% loss (max latency 250 ms), and 1.5 Mbit/s shared host-uplink bottleneck.
- Live lab PASS:
  - `out/lab/20261228-014250`: `chat_long` (extended with host-to-guest 300B UTF-8 traffic under `frame.limit 125`, restoring `frame.limit auto` in `finally`), `cell_coop`, `cell_slow_link`, and `cell_reload_join` PASSED.

## History
- 2026-12-27: Opened during follow-up review of main at 99cfca9b. No live gameplay verification or fix yet.
- 2026-12-28: Implemented scheduling fix and unit/simulator regression on `cq/w1-net-sched` (`9441c968`); verified FAIL->PASS under ASan+UBSan.
- 2026-12-28: Closed as `fixed` (`unreleased`) on `fix/coop-quality` after live lab PASS (`out/lab/20261228-014250`).
- 2026-12-28: released in 0.8.15.
