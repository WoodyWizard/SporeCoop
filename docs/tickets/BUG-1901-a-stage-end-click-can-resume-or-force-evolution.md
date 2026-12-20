---
id: BUG-1901
title: A stage-end click can resume or force evolution in the next world
status: fixed
kind: bug
stage: Cell, Creature
reported: 2026-12-19
source: Host world reset audit following BUG-1469 and BUG-1682
role: host
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 2cab46dc
tests: tests/own_progress_tests.cpp
switch: none (native regression against the pre-fix source at 41a9c0d7)
signature:
docs: docs/re/creature.md#creature-own-progress
related: BUG-1469, BUG-1682, BUG-1893
---

## Report

Hold a Cell History click while a partner is still progressing. Open another save within ten seconds. The pending click can resume in that save, or its first stage-end request can count as a second click.

## Root cause

The delayed click and the force window belonged to separate globals that survived the world reset. The old timestamp made a first request in the next save satisfy the second-click rule.

## Fix

Keep the pending Cell click, its phase and the override window in EndGate. Reset the complete gate when leaving the world, ending the session or disabling Own Progress.

## Verification

Native ASan/UBSan probe of the production progress handlers with a simulated game and network session.

- FAIL at `41a9c0d7` in `out/dec19/creature/before.log`. After a reset the queued click remained pending. A request at t=32 following a refusal at t=30 returned Force.
- PASS with `2cab46dc` in `out/dec19/creature/after.log`. No click remained pending. The first request returned Hold, and a second click in the same world still returned Force.
- PASS in `tests/own_progress_tests.cpp`, `tests/dna_tests.cpp` and `tests/revive_tests.cpp`.

## History

- 2026-12-19. Reproduced, fixed and verified locally on `fix/stability-dec19`.
- 2026-12-19: released in 0.8.9.
