---
id: BUG-1943
title: Direct spice gifts cross Space Rivals borders after war
status: fixed
kind: bug
stage: Space
reported: 2026-12-19
source: Space controls audit following BUG-1050 and BUG-1786
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 09efd363, 5243367e
tests: space_trade_war, space_give_pick
switch: space.gift_ally
signature:
docs:
related: BUG-1050, BUG-1786, BUG-1920, BUG-1939
---

## Report
A player could send direct spice gifts to a rival during war. An allied gift in flight
also entered the receiver's inventory after war had started.

## Root cause
The alliance policy in space_trade covered tools and colony trades. Direct Give uses
a separate K_GIFT path in spacecoop that checked membership alone. It could also
apply a delayed gift after a cargo restore without checking the current alliance.

## Fix
Use the selected eligible partner for the F9 button and check again before taking
spice. Reject a non-ally gift on delivery, including after a restore. Return its
cargo through K_GIFT_BACK, which must remain valid even after an alliance ends.

## Verification
- FAIL in out/lab/20261219-134327. The held gift was kept after war and a fresh gift
  took more spice from the sender.
- PASS in out/lab/20261219-134721. Both inventories matched the pre-gift snapshot,
  exactly one refund arrived and the wartime transfer took nothing. The three-player
  F9 test also gave ten units to the selected partner. No game faults.

## History
- 2026-12-19: reproduced, fixed and verified on fix/stability-dec19.
- 2026-12-19: released in 0.8.9.
