---
id: BUG-1838
title: Space: disabling trade also disables guest cargo restoration on rejoin
status: fixed
kind: bug
stage: Space
reported: 2026-12-13
source: Live settings audit of BUG-0678, BUG-0768, BUG-1037 and BUG-1415
role: guest
versions: 0.8.8.3
fixed_in: unreleased
branch: fix/ticket-regressions
commits: e5297ee6
tests: space_items_rejoin_trade_off, space_items_rejoin
switch: none (the lab toggles the actual space.trade setting and disables local recovery)
signature:
docs:
related: BUG-0678, BUG-0679, BUG-0768, BUG-1037, BUG-1415, BUG-1837
---

## Report
With trading disabled the rejoining guest kept the host's five units of spice and three charges
instead of its own seven units of another spice and nine charges. The guest reported zero restores.

## Root cause
The Space feature registry suppressed all trade messages and the inventory tick. Personal cargo
uses the same feature. A fresh report could never leave the guest and the saved inventory could
never return. This also left grants waiting for the unsent first report.

## Fix
Run the inventory tick even when trading is off. Keep the normal trade handler disabled and
route only the three inventory messages through the existing checks in that case. A module that
failed initialization receives no callbacks. No packet format changes.

## Verification
- FAIL in out/lab/20261213-215736. Trading stayed disabled, no restore ran, and the guest
  retained the wrong spice and charge count for the full 45 s check. The independent tutorial
  drive assertion also failed in this run (BUG-1837).
- PASS in out/lab/20261213-220102. With local inventory recovery disabled, the host sent its
  saved copy once and got one acknowledgement. Both players retained their own spice, charges
  and tools. The setting stayed off. Neither game reported a fault.
- PASS in out/lab/20261213-220144 with ordinary trading enabled.

## History
- 2026-12-13: reproduced in two games and fixed in e5297ee6.
