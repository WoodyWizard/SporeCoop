---
id: BUG-1915
title: Rivals accepts a late disputed finish before the session timeout
status: fixed
kind: desync
stage: Cell
reported: 2026-12-19
source: 15 and 29 second crossed-packet simulations after BUG-1907 and BUG-1912
role: host
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 8232e6c7
tests: tests/cell_rivals_tests.cpp
switch: cell.rivals_food_ack
signature:
docs:
related: BUG-1603, BUG-1907, BUG-1912
---

## Report
Before the guest received a six-point rollback, a delayed speculative progress packet
arrived at the host. A 15-second delay and a 29-second delay both promoted 994 to 1,000
food even though the session still allowed a delay of 30 seconds. This case precedes
guest receipt, so holding reports while a guest has a pending correction cannot cover it.

## Root cause
The tracker released a pending rollback after ten seconds. That deadline could pass
during a normal session stall. Both the finish and the saved rejoin floor were raised.

## Fix
Use at least the configured session timeout at dispatch, including the exact deadline,
with a ten-second minimum. Continue immediately on receipt or a legacy report. Keep a
finite fallback for a lost step on a world switch. A delay beyond this window is still
a limitation if other traffic keeps the connection alive.

## Verification
- FAIL in out/dec19/cell/late-before.log. Ten checks failed across the two simulated
  delays using the actual progress and rollback handlers.
- PASS in out/dec19/cell/late-after.log. The handler replay passed 79 checks. Both delays
  kept 994 food and 100 plant points after disconnect with no extra finish.
- PASS in out/dec19/cell/late-unit.log and out/dec19/cell/late-interop.log. The portable
  suite passed 387 checks including a 60-second load timeout, and the 20 combinations
  of old and new readers and writers retained the same field layout.

## History
- 2026-12-19: opened, corrected in 8232e6c7 and verified.
- 2026-12-19: released in 0.8.9.
