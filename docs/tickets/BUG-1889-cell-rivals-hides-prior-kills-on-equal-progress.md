---
id: BUG-1889
title: Cell Rivals hides prior kills on equal-progress reconnect
status: fixed
kind: bug
stage: Cell
reported: 2026-12-19
source: Native replay of BUG-1603 reconnect ordering
role: host
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 626acc96
tests: tests/cell_rivals_tests.cpp
switch: rivals.cell_rejoin_progress
signature:
docs: docs/re/cell.md
related: BUG-1603, BUG-1705
---

## Report
A guest had four PvP kills before disconnecting. After joining another slot with the same food
and parts the scoreboard showed zero. The next kill brought the count to one, and disconnecting
again left only the original four kills saved.

## Root cause
The host cleared the slot on leave and kept the old kill count under the stable player key.
It copied that count back only when the guest also needed food or parts restored. The guest
cannot correct the scoreboard because its progress reports carry no kill count.

## Fix
Merge the saved kill count on the first report for the new connection, including kills earned
before that report. Do this before deciding whether the guest needs a restore packet.
Further reports leave the running total alone.

## Verification
- FAIL on `41a9c0d7` in `out/dec19/cell/before.log`. The replay observed 0, 1 and 4 kills.
- PASS in `out/dec19/cell/crossing-after.log`. The same sequence produced 4, 5 and 5 kills.
  Unit cases cover repeated reports, a kill before the first report and a different player taking the slot.
- PASS in the native Cell Rivals suite (374 checks under ASan/UBSan, `out/dec19/cell/test-ack.log`).
  The packet replays use the production handlers with simulated game and transport calls.

## History
- 2026-12-19: Reproduced offline, fixed and covered by regression tests.
- 2026-12-19: released in 0.8.9.
