---
id: BUG-1834
title: Cell scale conversion skips the final growth tier for remote puppets
status: fixed
kind: desync
stage: Cell
reported: 2026-12-13
source: Regression audit of BUG-0519, BUG-1568, BUG-1750 and BUG-1796
role: both
versions: 0.8.8.3
fixed_in: unreleased
branch: fix/ticket-regressions
commits: 4f454746, 15a5cb9b
tests: cell_puppet_last_tier, cell_puppet_scale, tests/cell_tests.cpp, cell_rivals_wscale_fault
switch: cell.puppet_scale
signature:
docs: docs/re/cell.md#cell-kin-test-units
related: BUG-0519, BUG-1064, BUG-1512, BUG-1568, BUG-1750, BUG-1796
---

## Report
At food 920 on the host and 820 on the guest, the guest drew the host about 8 to 13 local
metres away from the projected position, even after the level change had settled.

## Root cause
Spawn and drive rejected scales of 10000 and above. The game's last scale is 15000. A level-nine
guest with scale 5000 therefore used the host's coordinates directly instead of multiplying by three.
The view centre and distance checks used different bounds.

## Fix
Use one conversion for spawn, movement, view centre and distance. Require both scales to be
within the measured range of 0.5 to 15000 inclusive. This also excludes non-finite factors.

## Verification
- FAIL in out/lab/20261213-214733. All 16 guest samples after respawn and movement exceeded
  the 1.5 metre threshold, with errors from 7.96 to 12.60 metres.
- PASS in out/lab/20261213-215048. Every sample was under 0.12 metres and both games reported
  zero faults. Native cases cover the old cutoff, the last tier in both directions, the largest
  ratio and invalid inputs.
- PASS in out/lab/20261213-215510. With opposite ends of the scale range the guest stayed within 0.9 metres of its start during the surge and neither game reported a fault.
- PASS in out/lab/20261213-215553. Both directions stayed within tolerance during two ordinary level changes.

## History
- 2026-12-13: opened, reproduced, fixed in 4f454746 and checked during the ticket audit.
