---
id: BUG-1966
title: Space: finale tests fail when the shared drive is already installed
status: fixed
kind: test
stage: Space
reported: 2026-12-19
source: Live follow-up to BUG-0198 and BUG-1837
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 2e129ef8
tests: space_finale, space_finale_alone
switch: none (test setup only)
signature:
docs:
related: BUG-0198, BUG-1559, BUG-1837
---

## Report
The joint and solo Core tests both reported a missing guest drive even though the guest
could zoom out, travel and receive the Staff of Life.

## Root cause
Together propagates tutorial unlocks. Installing the host's drive can put the same drive
on the guest before its setup command runs. The inventory check then returns already there.

## Fix
Check the two successful responses and require the actual interstellar drive key
2569FAE8 in the inventory. Keep all subsequent travel and reward checks.

## Verification
- FAIL in out/lab/20261219-144213. Both scenarios failed only on the shared drive setup.
- PASS in out/lab/20261219-145617. Both games had the drive, including the guest
  where it was already present. Joint and solo entry, subsequent flight, rejoin and
  the 42 remaining charges passed with zero faults.

## History
- 2026-12-19: opened and patched in 2e129ef8.
- 2026-12-19: released in 0.8.9.
