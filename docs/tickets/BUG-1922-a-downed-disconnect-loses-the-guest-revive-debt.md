---
id: BUG-1922
title: A downed disconnect loses the guest revive debt in Own Progress
status: fixed
kind: bug
stage: Creature
reported: 2026-12-19
source: Revive lifecycle audit following BUG-1472, BUG-1708 and BUG-1808
role: host
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 9767deb4
tests: tests/revive_tests.cpp
switch: none (native regression compared directly against the handlers at 47644c2e)
signature:
docs: docs/re/creature.md#creature-revive
related: BUG-1472, BUG-1533, BUG-1808, BUG-1921
---

## Report

In Own Progress, let a guest report 120 DNA with 5 existing revive debt. Disconnect it while downed, then inspect the saved guest progress record.

## Root cause

The own_progress.player leave hook removes the live DNA report before revive.player calculates the price. At that point the session can no longer resolve the guest key either. The price calculation saw zero DNA.

## Fix

Use the identity captured while the player was connected. Read the matching world's Creature record and add the death fee to its existing debt without sending a packet to a released slot. Ignore missing, wrong-stage and wrong-world records.

## Verification

The native ASan/UBSan probe runs the knockout, leave and pricing handlers with a simulated session and game.

- FAIL on `47644c2e` in `out/dec19b/creature/before.log`. The stored debt stayed at 5 after the live report was removed.
- PASS with `9767deb4` in `out/dec19b/creature/after.log`. The stored debt reached 17. Neither the guest's current DNA nor the host pool changed.
- PASS in `tests/revive_tests.cpp`, `tests/own_progress_tests.cpp` and `tests/dna_tests.cpp`.

## History

- 2026-12-19. Reproduced and fixed locally on `fix/stability-dec19`.
- 2026-12-19: released in 0.8.9.
