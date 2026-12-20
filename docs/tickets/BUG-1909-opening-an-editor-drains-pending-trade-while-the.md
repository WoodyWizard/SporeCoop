---
id: BUG-1909
title: Opening an editor drains pending trade while the guest cargo hold is unavailable
status: fixed
kind: bug
stage: Space
reported: 2026-12-19
source: Regression audit of BUG-1034, BUG-1788 and BUG-1814
role: guest
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: b6c177ed
tests: tests/space_tests.cpp, space_trade_restore
switch: space.trade_wait_restore
signature:
docs:
related: BUG-1034, BUG-1415, BUG-1788, BUG-1814, BUG-1908
---

## Report
A guest received a gift and sale during a slow hold restore. A short visit to the editor
cancelled both, even though the partner was still connected and the cargo had enough room.

## Root cause
The inventory is unavailable in an editor, so the restore check returned false. The queue
treated that as completion. Both handlers acknowledged zero delivery. The queue also lost
the originating world when handing work to the main loop.

## Fix
Keep queued deliveries through same-world editor visits. Check again at the deferred callback.
Carry the original epoch and return an unsuccessful acknowledgment for stale deliveries.
Verify sales by their export bonus, seller stock and colony purchases. GD-19 consumes the
sold spice at the colony, so a second copy in guest cargo would be a regression.

## Verification
- FAIL in out/lab/20261219-123153. Both queued operations vanished during simulated absence.
  The guest had 9 charges, the sender had 12 and the colony bought zero units.
- PASS in out/lab/20261219-123344. Both operations waited through the simulated absence.
  The guest had 14 charges, the sender kept 7 and the colony bought 10 units once. The seller
  received the export bonus and the guest's spice stayed unchanged. Both games had zero faults.

## History
- 2026-12-19: opened, corrected in b6c177ed and verified.
- 2026-12-19: released in 0.8.9.
