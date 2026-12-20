---
id: BUG-1953
title: The Space page can sell different spice than the selected offer
status: fixed
kind: bug
stage: Space
reported: 2026-12-19
source: Deferred Space page button audit after BUG-1814, BUG-1881 and BUG-1920
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: c9cec06c, 9faecb32, 2e0c3ef5
tests: space_buttons
switch: space.sale_button
signature:
docs:
related: BUG-1034, BUG-1786, BUG-1920
---

## Report
The guest clicked Offer 10 in Rivals. Switching to the shared budget before the
callback ran caused an immediate sale instead. A changing best deal could also take
a different cargo item or sell to another colony.

## Root cause
The Space page used best_deal to render the row. Its callback independently ran
best_deal and used that result without comparing it to what the player had chosen.

## Fix
Check mode, world, player identity, colony, resource key, unit price and quantity
against the displayed offer before removing any cargo. A changed deal requires a
new click.

## Verification
- FAIL in out/lab/20261219-134721. The stale offer consumed the spice as a sale.
- PASS in out/lab/20261219-135243. The stale offer left the cargo intact, then the fresh
  Sell button took spice.
- Native ASan/UBSan replay of the sale row and inventory debit path with
  simulated deals in out/dec19c/space/sale_before.log and sale_after.log rejected
  all eight mutations and allowed a matching deal.
- PASS in out/lab/20261219-140517. Repeated the stale deal and fresh sale checks after adding localized feedback for changed deals.

## History
- 2026-12-19: reproduced, fixed and verified on fix/stability-dec19.
- 2026-12-19: released in 0.8.9.
