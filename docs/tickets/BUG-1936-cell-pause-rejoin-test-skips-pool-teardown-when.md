---
id: BUG-1936
title: Cell pause rejoin test skips pool teardown when warm reconnect succeeds
status: fixed
kind: test
stage: Cell
reported: 2026-12-19
source: Lab 20261219-131258 on lane 3, Cell pause rejoin
role: guest
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: b81b1a14
tests: cell_pause_rejoin, cell_warm_reconnect
switch: none (test-only setup, the game keeps its normal reconnect policy)
signature:
docs: docs/re/cell.md#cell-rejoin-paused-heap, docs/re/cell.md#cell-sap-pending
related: BUG-0308, BUG-0348, BUG-0869
---

## Report
In the paused rejoin test the guest never left Cell. The script waited 150 seconds for
a load and the monitor reported a missing partner. Neither game reported a fault.

## Root cause
The test requires freeing the guest's old Cell pool while its collision queue is under
pressure. The game logs at 13:14:03 on both peers showed a successful warm reconnect
with no second world transfer. SimUpdate stayed paused. At 7680 pending entries the
collision guard reserved the remaining 512 slots for the engine. Spawning the partner
was held back along with other new cells.

## Fix
Only for the paused rejoin, suppress the guest's warm receipt while the join command
snapshots it. Restore the previous setting immediately, including when the command fails.
Check that the guest left Cell for the galaxy menu, loaded a fresh transfer, recovered
both partners and the mirrors, and returned with a valid collision queue. Keep the
monitor and fault checks active. Ordinary warm reconnects have their own test.

## Verification
- FAIL in out/lab/20261219-131258/cell_pause_rejoin.log. The paused guest kept the old
  world and the partner remained unspawned for consecutive trace samples.
- PASS in out/dec19b/cell/pause_probe.log for both initial settings and simulated join
  success and failure. The original setting was preserved in all four cases.
- PASS in out/lab/20261219-131722/cell_pause_rejoin.log. The guest received 3,171,978
  bytes and returned through the galaxy menu in 8.3 seconds. Peak pending entries reached
  7680 of 8192 before teardown. After loading, pending, open endpoints, duplicate minima
  and game faults were all zero. Both partners and the NPC mirrors returned.
- PASS in out/lab/20261219-131722/cell_warm_reconnect.log. The unchanged world resumed
  without an offer, with partners visible in 0.33 seconds and mirrors back in 0.35 seconds.
  The control after a host save received exactly one new offer and reloaded.

## History
- 2026-12-19: Reproduced, corrected the test setup and verified both reconnect paths.
- 2026-12-19: released in 0.8.9.
