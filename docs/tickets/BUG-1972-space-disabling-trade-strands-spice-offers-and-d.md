---
id: BUG-1972
title: Space: disabling trade strands spice offers and drops gift refunds
status: open
kind: bug
stage: Space
reported: 2026-12-19
source: Follow-up to BUG-0196, BUG-1838 and BUG-1920
role: both
versions: 0.8.8.7
fixed_in:
branch: fix/stability-dec19
commits: c9139da2
tests: space_trade_off
switch: trade.off_refund
signature:
docs:
related: BUG-0196, BUG-1491, BUG-1838, BUG-1920
---

## Report
An open offer hides when the trade setting switches off. The seller's spice remains reserved
until timeout. A late tool gift can be acknowledged by the transport without being delivered
or returned to its owner.

## Root cause
The disabled handler only forwarded inventory restoration messages. It discarded new orders
and the answers to existing orders. The disabled tick erased expired offers without replying.

## Fix
Decline pending offers, refuse late orders at their destination, and process acknowledgements
even with trade disabled. Recheck old Give, Offer, Sell and Accept actions before transfer.
Inventory restoration and already accepted deliveries keep their normal processing.

## Verification
- The lab scenario uses a forced session setting change to keep both games loaded. The regular
  F3 menu locks this setting during play. A guest using default settings models an order in flight.
- FAIL in out/lab/20261219-145039. The seller's reservation remained open and a late
  gift of five charges did not return.
- FAIL in out/dec19d/space/trade_off_before.log. The isolated handlers left one offer
  open, refunded zero charges and queued no reply.
- PASS in out/dec19d/space/trade_off_after.log. With simulated inventories, the updated
  handlers cleared the offer, queued its refusal and returned all five charges.
- Pending a post-fix space_trade_off run with both games.

## History
- 2026-12-19: opened and patched in c9139da2.
