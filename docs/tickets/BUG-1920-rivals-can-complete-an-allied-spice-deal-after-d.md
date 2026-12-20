---
id: BUG-1920
title: Rivals can complete an allied spice deal after declaring war
status: fixed
kind: bug
stage: Space
reported: 2026-12-19
source: Trade and diplomacy transition test extending BUG-1786
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: c1a267e7
tests: space_trade_war, space_trade
switch: trade.offer_alliance
signature:
docs:
related: BUG-0196, BUG-1786
---

## Report
Two Space rivals allied. The guest offered one spice unit. The host declared war
while the offer was open and could still pay the guest for that spice.

## Root cause
The code checked the alliance when the offer arrived. The pending list considered
only presence, time and the Rivals mode. The click handler trusted the stale row.

## Fix
Recheck the current relationship on receipt, while waiting and at acceptance.
Decline an invalid offer through its normal acknowledgment so the seller gets the
reserved spice back. Preserve ordinary purchases between allies.

## Verification
- FAIL in out/lab/20261219-130318. After both games reported war, the seller's
  stock went from 10 to 9 and the buyer's from 0 to 1. The buyer paid 11,246.
- PASS in out/lab/20261219-130512. The offer closed, a stale accept did nothing,
  the seller kept 10 and both wallets remained at 50,000. The normal allied sale,
  gift and switch back to Together in space_trade also passed.

## History
- 2026-12-19: opened, corrected in c1a267e7 and verified.
- 2026-12-19: released in 0.8.9.
