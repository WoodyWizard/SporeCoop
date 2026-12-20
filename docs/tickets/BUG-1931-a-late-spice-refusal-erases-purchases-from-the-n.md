---
id: BUG-1931
title: A late spice refusal erases purchases from the next demand window
status: fixed
kind: desync
stage: Space
reported: 2026-12-19
source: Expiry and seller ID reuse tests extending BUG-1814 and BUG-1869
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: ef54c285
tests: tests/space_tests.cpp
switch: none (native demand timing regression)
signature:
docs:
related: BUG-1814, BUG-1869
---

## Report
The colony buys eight units at the start of its next ten-minute window. A refusal for a sale in the previous window restores demand to 30 instead of leaving it at 22.

## Root cause
The tracker rolled the total over when the next sale arrived. A later undo used the planet alone, even when the reservation predated the new total. Replacing an observed sale with the same owner, seller and transaction ID did the same.

## Fix
Pass the original reservation time when undoing a local sale, reconciling a remote sale or replacing a pending sale. Ignore reservations from before the current window.

## Verification
- FAIL in out/dec19b/space_before.log. Three checks failed across a sale at second 599 and new purchases at second 601.
- PASS in out/dec19b/space_after.log with ASan and UBSan. Local and observed refusals leave 22 units available. Replacing an expired sale leaves 16, then a partial acceptance releases three units.

## History
- 2026-12-19: opened, corrected in ef54c285 and verified.
- 2026-12-19: released in 0.8.9.
