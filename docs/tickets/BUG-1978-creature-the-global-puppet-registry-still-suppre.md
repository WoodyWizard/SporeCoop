---
id: BUG-1978
title: Creature: the global puppet registry still suppresses AI at a recycled address
status: fixed
kind: bug
stage: Creature
reported: 2026-12-19
source: BUG-0426 follow-up audit, game.cpp is_puppet and puppets
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: f3d6c121
tests: puppet_freed, puppet_identity_off
signature:
docs:
related: BUG-0426, BUG-0507, BUG-1831, BUG-0842
---

## Report
A creature created where a puppet or proxy once lived could be treated as a remote
actor until the old registration was cleared. Its native AI would be skipped and
the save filter or pack logic could misclassify it.

## Root cause
The per-player Remote binding checked serials after BUG-1831, but the shared
`game::is_puppet` and `game::puppets` paths still used a vector of addresses.
`h_NPCTickAI` used the latter registration independently of the Remote.

## Fix
Capture a LiveRef at registration and refresh it when a new actor occupies an old
address. Check the game's current AI receiver directly against its saved serial.
For held references, verify list membership before reading the serial. Take a
filtered snapshot for iteration. `coop.fix game.puppet_identity off` restores
address-only classification.

## Verification
`puppet_freed` exercises the Remote and global registration separately. The
`coop.puppet identity` probe substitutes the live avatar in a copy of a registered
puppet reference. Both the AI decision and the list filter must reject that
replacement. Real game-side destruction and recreation follow in the same test.

- FAIL in out/lab/20261219-145505, GOG 2024, lane 7, `puppet_identity_off`.
  With `game.puppet_identity` disabled the old Remote check still passed but the
  global registration accepted the replacement (`registry_rejected=0`).
- PASS in out/lab/20261219-145505, `puppet_freed`. Both paths rejected the
  substitution (`registry_rejected=1`). After two device resets and three actual
  game-side destructions the puppet reappeared within 0.6 m of the host each
  time. Both games reported zero faults. The test isolates the identity check,
  without claiming to reproduce natural address reuse or a damaged save.

## History
- 2026-12-19: opened.
- 2026-12-19: verified the shared registration separately from the Remote lookup.
- 2026-12-19: released in 0.8.9.
