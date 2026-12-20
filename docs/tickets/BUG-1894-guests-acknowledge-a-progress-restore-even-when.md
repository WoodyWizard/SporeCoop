---
id: BUG-1894
title: Guests acknowledge a progress restore even when the avatar or Cell is unavailable
status: fixed
kind: desync
stage: Cell, Creature
reported: 2026-12-19
source: Rejoin audit following BUG-1469, BUG-1771 and BUG-1868
role: guest
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: fe59a669
tests: tests/own_progress_tests.cpp
switch: none (native regression against the pre-fix source at 41a9c0d7)
signature:
docs: docs/re/creature.md#creature-own-progress
related: BUG-1469, BUG-1771, BUG-1868
---

## Report

Remove the Creature avatar after the guest requests progress but before kSet arrives. A guest can acknowledge the restore without applying it, then report the host copy as its own. A failed Cell restore has the same effect.

## Root cause

The write path returned early on missing values or ignored a failed setter. The packet handler unconditionally marked the stage synchronized, also for a record whose embedded stage differed from the requested stage.

## Fix

Check the local snapshot and embedded stage before restoring. Propagate failed writes and keep the existing kAsk retry active. Preserve the Rivals Cell restore owner and its Creature starter allowance.

## Verification

Native ASan/UBSan probe of the production progress handlers with a simulated game and network session.

- FAIL at `41a9c0d7` in `out/dec19/creature/before.log`. Both fresh and returning guests synchronized with a missing avatar. Failed Cell writes and mismatched payload stages also acknowledged the restore.
- PASS with `fe59a669` in `out/dec19/creature/after.log`. All four cases remained unsynchronized and available for retry. A subsequent valid restore succeeded.
- PASS in `tests/own_progress_tests.cpp`, `tests/dna_tests.cpp` and `tests/revive_tests.cpp`.

## History

- 2026-12-19. Reproduced, fixed and verified locally on `fix/stability-dec19`.
- 2026-12-19: released in 0.8.9.
