---
id: BUG-1836
title: Space: retries during a slow cargo restore let rewards through just before the hold is replaced
status: fixed
kind: bug
stage: Space
reported: 2026-12-13
source: Live regression test of BUG-0678, BUG-1034, BUG-1415 and BUG-1828
role: guest
versions: 0.8.8.3
fixed_in: unreleased
branch: fix/ticket-regressions
commits: 6ced47f4
tests: tests/space_tests.cpp, space_grant_restore
switch: space.grant_wait_restore
signature:
docs:
related: BUG-0678, BUG-0786, BUG-1034, BUG-1415, BUG-1828
---

## Report
A guest rejoined and earned five spice, a mission tool and a contract tool while waiting for the
personal cargo hold. The game reported all three grants, then the restored hold erased them.

## Root cause
The host retries every ten seconds. The guest's twenty-second timeout started with its first report
and ignored the replies it could not yet apply. When the guest released the delayed restore, grants
could enter the temporary hold just before the host's next retry replaced it. The badge manager
uses the same timeout rule. The lab delayed the cargo restore deliberately.

## Fix
Refresh the deadline for a valid positive reply to an open restore in the same world, including
retries that have to wait. Routine outgoing reports cannot extend it. A silent host still times out.
Exercise two retries before releasing the restore. Dismiss any outstanding promotion caption before
checking Steve's gift, which the game withholds during a cinematic.

## Verification
- FAIL in out/lab/20261213-215209. The guest applied spice and both tools at 44.599 to 44.602 s.
  At 44.644 s the restore removed three items. No spice or tools remained. Steve's gift was still
  pending during a cinematic, so its absence alone did not establish a lost item.
- PASS in out/lab/20261213-215602. The restore finished first, followed by both tools and five
  spice. The guest also received the Staff of Life and both games reported zero faults.
- PASS in the native RestoreWindow cases for retries, silence, a different world and a completed
  restore. A gap of more than twenty seconds without any reply remains outside this case.

## History
- 2026-12-13: opened from the extended reward test and fixed in 6ced47f4.
