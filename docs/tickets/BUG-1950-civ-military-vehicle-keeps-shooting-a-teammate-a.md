---
id: BUG-1950
title: Civ military vehicle keeps shooting a teammate after a new order on a vanished creature
status: fixed
kind: bug
stage: Civ
reported: 2026-12-19
source: Gameplay command audit combining BUG-0899 and BUG-0970
role: guest
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: c06696d3
tests: ff_civ, civ_guest_creature
switch: civ.ff_retarget
signature:
docs:
related: BUG-0899, BUG-0970, BUG-0973
---

## Report
In Civ Together, have a guest military vehicle attack a host vehicle with friendly fire enabled.
Retarget to a creature that has already left the area on the host. The vehicle accepts the
move but keeps firing on the host.

## Root cause
The missing-creature path handles the order as a move and exits early. It skipped cancellation
of the previous friendly-fire order, which runs independently of the native movement.

## Fix
Cancel that vehicle's friendly-fire order when accepting the fallback move. Leave orders
of other vehicles untouched.

## Verification
- FAIL in out/lab/20261219-134600, ff_civ. After the host accepted a move, the old target lost health from 365 to 302. Two attacks stayed active.
- PASS in out/lab/20261219-134721, ff_civ. The old target stayed at 365 HP for 2.5 seconds. Only the other vehicle retained its attack. The test disabled wild creature sync for this step to simulate a late order.
- PASS in out/lab/20261219-134721, civ_guest_creature. Both vehicles approached the destination on both games with zero command rejections. Both scenarios had zero faults.

## History
- 2026-12-19: reproduced, fixed in c06696d3 and verified in the lab.
- 2026-12-19: released in 0.8.9.
