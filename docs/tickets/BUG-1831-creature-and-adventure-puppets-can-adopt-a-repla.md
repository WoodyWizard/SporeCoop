---
id: BUG-1831
title: Creature and Adventure puppets can adopt a replacement creature at a recycled address
status: fixed
kind: bug
stage: Creature, Adventure
reported: 2026-12-13
source: Lifetime audit of BUG-0426, BUG-0507 and BUG-1714
role: both
versions: 0.8.8.3
fixed_in: unreleased
branch: fix/ticket-regressions
commits: 4d9bb5c9
tests: puppet_freed, anim_teardown, tools/tests/coop_puppet_freed.py
switch: none (identity checks stay enabled during cleanup)
signature:
docs:
related: BUG-0091, BUG-0426, BUG-0507, BUG-1714
---

## Report
A remote player could be associated with a different live creature at the same address. Repeated
calls could accept a stale binding. This can direct animations or removal to an unrelated creature.
The experiment demonstrated an identity error. It did not reproduce a crash.

## Root cause
The serial was held in a global pointer table. A failed lookup or a table reset removed evidence
needed for the next lookup, and a missing entry was treated as valid. Some code paths checked only
the creature class. The Creature and Adventure adapters share this lifetime rule.

## Fix
Store the original serial with each remote at spawn. Check live membership before reading a serial
and keep the comparison read-only. Use that identity for driving, animation, cocoon, overlay and
cleanup. Retain the original serial when tracking strays. Preserve newer proxy registrations.

## Verification
- FAIL in out/lab/20261213-214158. On a copy of the remote binding the test substituted another
  live creature without changing the saved identity. Both queries accepted it (1, 1).
- PASS in out/lab/20261213-214641. Both queries rejected it (0, 0), the real binding still worked,
  and both device resets and three actual game-side destructions recovered with zero reported faults.
  The identity substitution was controlled. The lab case ran in Creature, without an Adventure replay.
- PASS in out/lab/20261213-220227. Across six menu and world transitions the guest dropped 73 stale
  animations, played 212 live animations and never animated or despawned an unlisted creature.

## History
- 2026-12-13: opened, reproduced, fixed in 4d9bb5c9 and checked during the ticket audit.
