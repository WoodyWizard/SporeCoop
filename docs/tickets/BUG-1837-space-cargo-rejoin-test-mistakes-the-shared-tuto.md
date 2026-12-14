---
id: BUG-1837
title: Space: cargo rejoin test mistakes the shared tutorial drive for a private tool
status: fixed
kind: test
stage: Space
reported: 2026-12-13
source: Live regression of BUG-0678 after BUG-1559, BUG-1648 and BUG-1731
role: both
versions: 0.8.8.3
fixed_in: unreleased
branch: fix/ticket-regressions
commits: e5297ee6
tests: space_items_rejoin
switch: none (test fixture only)
signature:
docs:
related: BUG-0678, BUG-1559, BUG-1648, BUG-1731
---

## Report
The cargo test failed its host isolation check even though both inventories had the correct spice
and charge counts. The host gained the interstellar drive added to the guest before the rejoin.

## Root cause
Space Together shares tutorial unlocks in both directions. The host log recorded the tutorial
sync granting one drive before the guest left. The original test still expected a private drive.

## Fix
Use Shield as the guest-only marker and compare its exact key on both machines. Keep the full
item comparison, spice types and charge counts. Tutorial sharing stays active.

## Verification
- FAIL in out/lab/20261213-215751. The host received the shared drive at 8.718 s.
- PASS in out/lab/20261213-220144. Shield stayed with the guest only. Both cargo lists, spice
  counts and charges matched their owners after the rejoin.

## History
- 2026-12-13: reproduced in two games and fixed in e5297ee6.
