---
id: BUG-1895
title: Restoring guest progress erases Creature rewards received while joining
status: fixed
kind: bug
stage: Creature
reported: 2026-12-19
source: Guest reward audit following BUG-1469 and BUG-1868
role: guest
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 2d199868
tests: tests/own_progress_tests.cpp
switch: none (native regression against the pre-fix source at 41a9c0d7)
signature:
docs: docs/re/creature.md#creature-own-progress
related: BUG-1469, BUG-1868, BUG-1894, BUG-1896, BUG-1906
---

## Report

Credit a guest with 20 DNA for a friend while its avatar exists but the copied host world still holds 400 DNA. Restore a guest wallet of 100, an evolution bar of 150 and a revive debt of 5.

## Root cause

Reward handling used avatar presence as the payment gate. The restore then overwrote the payment. Applying a reward before the following debt message could also use the wrong revive balance.

## Fix

Queue the gross reward until the guest has restored its own wallet and the matching Together debt. Deduct debt from spendable DNA and advance evolution by the gross reward. Rivals can restore without a debt packet.

## Verification

Native ASan/UBSan probe of the production progress handlers with a simulated game and network session.

- FAIL at `41a9c0d7` in `out/dec19/creature/before.log`. The friend reward modified the host copy and disappeared on restore. The guest ended with 100 DNA, 150 evolution and 5 debt.
- PASS with `2d199868` in `out/dec19/creature/after.log`. The copy stayed unchanged. The guest received 115 DNA and 170 evolution with zero debt. Another tick did not repeat the reward.
- PASS in `tests/own_progress_tests.cpp`, `tests/dna_tests.cpp` and `tests/revive_tests.cpp`.

## History

- 2026-12-19. Reproduced, fixed and verified locally on `fix/stability-dec19`.
- 2026-12-19: released in 0.8.9.
