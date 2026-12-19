---
id: BUG-1976
title: Space: allies test requests landing while the ship is still approaching the colony
status: open
kind: test
stage: Space
reported: 2026-12-19
source: Live follow-up to BUG-0197, BUG-1881 and BUG-1902
role: guest
versions: 0.8.8.7
fixed_in:
branch: fix/stability-dec19
commits: 2e06ef96, 64b89bc0
tests: space_allies
switch: none (test navigation only)
signature:
docs:
related: BUG-0197, BUG-1881, BUG-1902
---

## Report
The allied colony test reached the right planet but could not land. City and raid checks
then failed while the guest was still in system view.

## Root cause
The active planet changes before the ship finishes its approach. The script requested
landing immediately and waited for a transition the game had refused. The shared approach
helper only searched P-prefixed targets. The game reports tech 5 colonies with a C prefix.

## Fix
Use the shared land_on helper to target the planet and wait for arrival and permission
to land. Confirm the expected planet after landing. Stop before checking city and raid state
if the landing itself fails. Match both planet and colony prefixes with the exact requested ID.

## Verification
- FAIL in out/lab/20261219-144213. Fly there reached star 4587532 and the active colony
  0046000C. The game rejected the only landing request.
- FAIL in out/lab/20261219-145617. The first patch did not select the colony target.
- PASS in out/dec19d/space/landing.log. A simulated approach verified both target types,
  delayed arrival and a rejected landing. No forced landing is used.
- Pending a space_allies rerun with both landing fixes.

## History
- 2026-12-19: opened and patched in 2e06ef96.
- 2026-12-19: added colony targets to the approach helper in 64b89bc0.
