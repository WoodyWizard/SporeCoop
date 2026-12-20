---
id: BUG-1916
title: Cell Rivals stale progress can finish a race after the network deadline
status: fixed
kind: desync
stage: Cell
reported: 2026-12-19
source: Native crossed-report replay of BUG-1915 with a simulated session
role: host
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 3663ff69
tests: tests/cell_rivals_tests.cpp
switch: cell.rivals_food_ack
signature:
docs: docs/re/cell.md
related: BUG-1907, BUG-1912, BUG-1915, BUG-1917
---

## Report
The guest was still connected 75 seconds after a contested six-point plant. The host
promoted an old progress packet from 994 food to 1000 and awarded a finish before a receipt
arrived. The session timeout was 30 seconds.

## Root cause
The wait expired on elapsed time alone. Other session traffic can keep the connection
alive even when a particular progress report or correction is delayed. The host had no
way to distinguish that case from a guest that genuinely left the world.

## Fix
Append the guest's local world serial after the existing optional receipt. While the same
guest world is open, require the matching receipt even after the timeout. A different
serial or a slot reset clears the wait. Keep the original deadline for older peers without
a serial. The host only compares reports from one guest. No global clock is required.

## Verification
- FAIL on `47644c2e` in `out/dec19b/cell/before.log`. The simulated 75-second delay awarded a finish
  and saved the rejected six points.
- PASS in `out/dec19b/cell/reload.log`. At 75 seconds the race stayed open, food stayed
  at 994, and the guest could still acknowledge the correction.
  The 121 native checks exercise production handlers with simulated engine calls and transport.
- PASS in `out/dec19b/cell/test-after.log` with 402 ASan/UBSan checks. Mixed builds passed
  20 cases each against `41a9c0d7` and `47644c2e` in `out/dec19b/cell/interop.log` and
  `out/dec19b/cell/interop_476.log`.

## History
- 2026-12-19: Reproduced offline, fixed and verified.
- 2026-12-19: released in 0.8.9.
