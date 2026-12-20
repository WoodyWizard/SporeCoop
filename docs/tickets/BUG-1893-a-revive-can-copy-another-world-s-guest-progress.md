---
id: BUG-1893
title: A revive can copy another world's guest progress before the first report
status: fixed
kind: bug
stage: Creature
reported: 2026-12-19
source: World transition audit following BUG-1472 and BUG-1751
role: host
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 2cab46dc
tests: tests/own_progress_tests.cpp
switch: none (native regression against the pre-fix source at 41a9c0d7)
signature:
docs: docs/re/creature.md#creature-own-progress
related: BUG-1472, BUG-1751, BUG-1901
---

## Report

Enter a different save while a guest has a recorded 777 DNA and outstanding revive debt. Apply a revive fee before the first fresh report. The prior save can supply the guest DNA used for pricing and restoration.

## Root cause

The live progress table survived the world reset. A charge replaced the record world and reset the debt but kept the old values. A report during an unidentified world could also erase the world identity while retaining the old debt.

## Fix

Clear live progress at world reset and bind values and debt to the same world. Ignore unidentified reports over a known record, exclude incomplete records from persistence and check the host debt against the current world.

## Verification

Native ASan/UBSan probe of the production progress handlers with a simulated game and network session.

- FAIL at `41a9c0d7` in `out/dec19/creature/before.log`. The old wallet remained visible to revive pricing and restore_for returned the previous 777 DNA. Passing through world 0 carried 80 debt into the new world.
- PASS with `2cab46dc` in `out/dec19/creature/after.log`. Live DNA became unavailable. A new charge of 5 had no restorable values until the first report, and neither the guest nor host inherited another save's debt.
- PASS in `tests/own_progress_tests.cpp`, `tests/dna_tests.cpp` and `tests/revive_tests.cpp`.

## History

- 2026-12-19. Reproduced, fixed and verified locally on `fix/stability-dec19`.
- 2026-12-19: released in 0.8.9.
