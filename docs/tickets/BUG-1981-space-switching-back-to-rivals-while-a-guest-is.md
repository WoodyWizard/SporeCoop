---
id: BUG-1981
title: Space: switching back to Rivals while a guest is away subtracts the shared budget twice
status: fixed
kind: bug
stage: Space
reported: 2026-12-19
source: Follow-up to BUG-0192, BUG-0813 and BUG-1414
role: guest
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 38a5b044
tests: space_merge_away
switch: space.resplit_away
signature:
docs:
related: BUG-0192, BUG-0813, BUG-1029, BUG-1414
---

## Report
A guest returning from an editor could lose the entire private budget if the host switched from Rivals to Allies and back during the absence. Both players should have had 53000 each.

## Root cause
The guest correctly held off applying the shared balance until it could reconcile the merge. A second split subtracted the full merged balance from the guest's private money even though that balance had never been applied. The host had already returned to Rivals and ignored the obsolete merge correction.

## Fix
When a split overtakes an outstanding merge in the same Space world, subtract only the amount the host credited for this guest. Preserve any pending split and unreported local balance change. If the guest has no known balance in this world, request the stored share from the host (`38a5b044`, `COOP_FIX("space.resplit_away", "BUG-1981")`).

## Verification
- FAIL in `out/lab/20261219-145540`: a second switch before the guest returned left the host with 53000 and the guest with 0.
- FAIL in `out/dec19d/space/resplit_before.log` / PASS in `out/dec19d/space/resplit_after.log`.
- PASS in `out/lab/20261219-182653` (`space_merge_away`, 52 s, 0 faults on both games: both single merge while away and Rivals -> Allies -> Rivals resplit while away produced the exact expected budgets).

## History
- 2026-12-19: opened and patched in `38a5b044`; verified live in `out/lab/20261219-182653`.
- 2026-12-19: released in 0.8.9.
