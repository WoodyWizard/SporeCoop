---
id: BUG-1967
title: Space: a queued Core flight can teleport a player after Rivals starts
status: fixed
kind: bug
stage: Space
reported: 2026-12-19
source: Follow-up to BUG-0192, BUG-0198 and BUG-1815
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: d1d4865f
tests: space_finale_fly
switch: space.finale_rivals_cancel
signature:
docs:
related: BUG-0192, BUG-0198, BUG-1045, BUG-1815
---

## Report
A player who ordered Fly to a partner near the Core in Together could arrive after the
host switched to Rivals. New orders were already blocked in that mode.

## Root cause
The flight checks the mode when queued. The main loop may execute the actual teleport up
to 30 seconds later. Pending joint entry operations used the original decision as well.

## Fix
Cancel a pending flight, wait or joint entry on the first Rivals update. Recheck at the
outside-frame flight and entry callbacks. Native solo entry and the Rivals race remain available.

## Verification
- FAIL in out/lab/20261219-144430. Rivals was active before the scheduled step. The guest
  teleported from home 4587573 to 7733305 anyway.
- PASS in out/lab/20261219-145540. The order cleared, the guest stayed at 4587573 and
  both games reported zero faults.

## History
- 2026-12-19: opened and patched in d1d4865f.
- 2026-12-19: released in 0.8.9.
