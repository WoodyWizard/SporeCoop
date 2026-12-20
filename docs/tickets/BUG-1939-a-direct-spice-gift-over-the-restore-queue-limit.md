---
id: BUG-1939
title: A direct spice gift over the restore queue limit vanishes on rejoin
status: fixed
kind: bug
stage: Space
reported: 2026-12-19
source: Testing the 65th K_GIFT after observing the 65th K_TOOL in BUG-1938
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 18d6d4e4
tests: space_trade_restore_spice
switch: space.gift_full_hold
signature:
docs:
related: BUG-1415, BUG-1937, BUG-1938
---

## Report
The 65th direct spice gift disappeared during an inventory restore. Both parties had cargo space.

## Root cause
The separate spice protocol used its waiting queue only while it had space. The full case credited the extra item to the temporary copy and the restore erased it.

## Fix
Use the existing return message when the restore queue cannot hold another item. The first 64 deliveries still wait for personal cargo.

## Verification
- FAIL in out/lab/20261219-131714. With 81 units available after the separate outgoing-gift check, the sender kept 16 and the guest recovered only 64. The last unit was lost.
- PASS in out/lab/20261219-131912. The outgoing check could no longer create a duplicate. Starting from 80 units the sender retained 16 and the guest got 64. No spice was added to the temporary hold.

## History
- 2026-12-19: opened, corrected in 18d6d4e4 and verified.
- 2026-12-19: released in 0.8.9.
