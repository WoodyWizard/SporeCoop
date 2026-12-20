---
id: BUG-1902
title: Space map test fires the colony tool before the ship can land
status: fixed
kind: test
stage: Space
reported: 2026-12-19
source: Regression audit of BUG-1881 and BUG-0195
role: guest
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 223beecc, 7c5d171a
tests: space_map
switch: none (test preconditions only)
signature:
docs:
related: BUG-0195, BUG-1787, BUG-1881
---

## Report
The map test could request a landing before the ship arrived. Even a successful landing
led to a missing map marker and failed travel and reconnect checks.

## Root cause
A distance threshold did not imply that the native landing checks passed. Together also
shares colonies founded with the live tool. An adopted colony has no personal marker.

## Fix
Wait for arrival and the native landing check at the selected planet. Assert reciprocal
sharing after the live tool fires. Add a separate guest-only colony via the record fixture
for the personal marker, travel button and restore checks. Require a fresh world on rejoin.

## Verification
- FAIL in out/lab/20261219-121916. The landing command refused the request.
- FAIL in out/lab/20261219-122439. After landing, the host adopted Vulpica, but the test
  still expected a guest-only colony.
- PASS in out/lab/20261219-122654. Shared Vulpica and personal Hecchelos both survived the
  reload. The marker, button, travel and zero-fault checks passed.

## History
- 2026-12-19: opened, corrected in 223beecc and verified.
- 2026-12-19: released in 0.8.9.
