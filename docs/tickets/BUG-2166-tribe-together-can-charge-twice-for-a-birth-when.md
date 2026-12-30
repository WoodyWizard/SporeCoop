---
id: BUG-2166
title: Tribe Together can charge twice for a birth when food arrives in the same frame
status: open
kind: bug
stage: Tribe
reported: 2026-12-29
source: Local review of Tribe Rivals
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-0671, BUG-0824, BUG-0106
---

## Report
In Tribe Together a guest pays 10 food for a baby. If another guest contributes even one unit of food before the host next samples the pool, the relayed birth can deduct 10 again. Near the food floor it can instead reject the birth callback despite the earlier payment.

## Root cause
The host applies individual MSG_RES_ADD entries in mods/coop/shared.cpp:756-785. The separate tracker in tribe.cpp:3935-3976 infers a payment from the net decrease in shared stock between observations. A debit of 10 and gain of 1 between samples give only 9 units of purchase credit. At tribe.cpp:4248-4269 the relayed birth checks for the full 10. With no matching credit it deducts another 10 from the pool or rejects the callback if less remains. The fallback at 4371-4386 uses the same check.

## Fix
Open. Account for the accepted purchase once by buyer and action, and reconcile it with the corresponding food change. Preserve support for delayed payment and an absent hut effect. Check both orders, a simultaneous gain, and a low balance. Ensure an unrelated spend cannot stand in for another buyer's payment.

## Verification
An isolated C++ host model used the production SharedLedger, ResAdd codec, direct resource application, Together payment tracker, local deduction and relayed birth branch. At an initial 60, MSG_RES_ADD from A for -10 and B for +1 before the next sample yielded 51 before birth, purchase credit 9 and exactly one child at 41 instead of 51. With a gain of 10 the final stock was 50 instead of 60.

With no gain the final stock was 50. Inserting one sample between the -10 and +1 yielded 51 and one birth. At an initial 15 the combined updates left 6 and rejected the relayed birth, whereas separate samples left 6 and allowed it.

The probe simulated the pool, timing, available population quota and native birth. It did not run the later fallback for a rejected birth. Extend the live coop_tribe_guest_baby check with a second guest contributing food and compare the final shared balance and roster on all games.

## History
- 2026-12-29: Opened from the review of c4c41e0d with isolated controls.
