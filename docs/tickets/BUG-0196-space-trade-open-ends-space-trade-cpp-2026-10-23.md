---
id: BUG-0196
title: Space trade: open ends (space_trade.cpp, 2026-10-23)
status: open
kind: feature
stage: Space
reported: 2026-10-23
source: docs/known-issues.md (ticket backfilled 2026-10-27)
role: both
versions: 0.7.2.4 (main) and earlier
fixed_in:
branch:
commits:
tests: space_trade, space_trade_end, space_sale_end, space_trade_war, space_trade_off
signature:
docs:
related: BUG-0542, BUG-1648, BUG-1733, BUG-1814, BUG-1869, BUG-1920, BUG-1938, BUG-1953, BUG-1972
---

## Report
* If the final reply is lost after delivery, the sender knows the message reached a direct peer
  but cannot reconstruct a partial refusal. Check a nearly full tool at disconnect and a sale
  that only partly fits the remaining demand. A guest-to-guest transfer also depends on the
  receiver's final reply.
* Colony demand is shared per planet during play. Restarting the owner's process still clears
  the ten-minute history. The 30-unit limit applies to Together exports, not Rivals offers.

## Root cause
Transport acknowledgement does not encode how many units fit. ColonyDemandTracker keeps
the demand window in memory. Rival offers wait for an explicit decision and use separate money.

## Fix
BUG-0542 and BUG-1733 handle acknowledged deliveries on disconnect. BUG-1648 distinguishes
the host's relay from final delivery. BUG-1814 and BUG-1869 enforce the shared limit and undo
unfilled demand. BUG-1920 and BUG-1953 reject stale offers. BUG-1972 covers settings transitions.
The trade test includes Rivals and F9 uses paged rows.

## Verification
- PASS in out/lab/20261219-130512. space_trade, space_trade_end, space_sale_end and
  space_trade_war checked ordinary partial returns, delivery accounting and rival budgets.
- PASS in out/lab/20261219-140517. space_buttons checked a stale offer against a new sale.
- A partial return with a lost final reply was not reproduced by these runs.
- PASS in out/lab/20261219-144213. space_trade exercised a partial tool gift, an ordinary
  export, a paid Rivals purchase and a refund on ending the mode.
- PASS in out/lab/20261219-145540. space_trade_off checked a pending offer, a stale
  action and a late gift across a forced change to the trade setting.

## History
- 2026-10-23: first recorded in docs/known-issues.md.
- 2026-10-27: ticket backfilled from docs/known-issues.md (every entry carries its ticket id, CLAUDE.md 1).
- 2026-11-04 (fix/w42-space-play): "a gift or sale on its way when the own session ends comes back" fixed as
  BUG-0542 (trade.delivered, test space_trade_end): a gift or sale the partner's side acknowledged stays with the
  partner. Still open from this list: the leftover that did not fit is lost when its answer is lost; a partner who
  leaves right after receiving is still refunded by the "partner left" path (its BYE may overtake its answer, not
  seen); the demand cap per seller game (two sellers get 30 each, forgotten on a restart); NPC spice prices are big
  next to the fixture's money (by design, the game's values).
- 2026-12-19: reviewed current game code and regression coverage. Narrowed the remaining scope.
