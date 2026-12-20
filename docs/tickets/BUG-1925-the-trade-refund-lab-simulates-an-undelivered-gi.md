---
id: BUG-1925
title: The trade refund lab simulates an undelivered gift after transport has acknowledged it
status: fixed
kind: test
stage: Space
reported: 2026-12-19
source: Three failed refund and reload cases after the disconnect rule in BUG-1733
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 98e62e77
tests: space_trade_reload, space_trade_reload_same, space_trade_refund, space_trade_end, space_sale_end
switch: none (test setup only)
signature:
docs:
related: BUG-0058, BUG-0225, BUG-0542, BUG-1733
---

## Report
Three refund cases left the sender with seven charges instead of twelve.
The test supposedly stopped the gift before it reached the recipient.

## Root cause
Receiver-side hold 1 ignored a gift after reliable transport had acknowledged it.
BUG-1733 correctly suppresses a refund on disconnect for that delivered packet.
An item accepted by the game with a lost reply must stay with its recipient.

## Fix
Add one-shot sender hold 3 to the test commands. Keep the outgoing record after
deducting the charges and stop this gift before transport. In the refund scenario
also deliver one real gift with the reply suppressed, then disconnect with both
records pending. Check the final inventories on both machines.

## Verification
- FAIL in out/lab/20261219-130225 for all three refund and reload tests.
  Both reload cases reported delivered=1 and later kept_at_end=1.
- PASS in out/lab/20261219-130512. The sender recovered the five unsent charges
  in the correct save. The real delivered gift stayed with its recipient. After
  the disconnect, the host had 12 and the guest 15 of the original 27.
  The ordinary lost-reply gift and sale checks passed as well.

## History
- 2026-12-19: opened, corrected in 98e62e77 and verified.
- 2026-12-19: released in 0.8.9.
