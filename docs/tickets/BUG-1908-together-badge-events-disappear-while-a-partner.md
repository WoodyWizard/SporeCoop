---
id: BUG-1908
title: Together badge events disappear while a partner is in an editor
status: fixed
kind: bug
stage: Space
reported: 2026-12-19
source: Regression audit of BUG-1672, BUG-1788 and BUG-1869
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 10a7a47b
tests: space_badge_editor, tools/tests/coop_space_badge_editor.py
switch: space.coop_badges
signature:
docs:
related: BUG-1672, BUG-1735, BUG-1788, BUG-1869
---

## Report
A partner earned six points of shared Gopher progress. Only the point earned before
the editor visit appeared on the other player's game. Both directions were affected.

## Root cause
Receipt required a running Space mode even though its world survives an editor visit.
The deferred callback also consumed the queue before checking manager availability.

## Fix
Accept shared progress while the Space world remains open. Keep the bounded queue in
that world until the game, manager and personal restore are ready. Clear stale work on
world or session changes. Preserve the event allowlist, the Rivals and other-save guards
and suppression of echoed events. Keep the personal snapshot switch independent.

## Verification
- FAIL in out/lab/20261219-122900. The guest reached 1 instead of 6 and the host reached
  7 instead of 12 with two increments sent during the simulated editor visit.
- PASS in out/lab/20261219-123055. The counters reached 6 and 12. Neither sender received
  a duplicate. The local diplomacy event stayed local and both instances reported zero faults.

## History
- 2026-12-19: opened, corrected in 10a7a47b and verified.
- 2026-12-19: released in 0.8.9.
