---
id: BUG-1906
title: Queued Creature rewards follow a guest into another save
status: fixed
kind: bug
stage: Creature
reported: 2026-12-19
source: World-bound reward audit following BUG-1422 and BUG-1868
role: guest
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 2d199868
tests: tests/own_progress_tests.cpp
switch: none (native regression against the pre-fix source at 41a9c0d7)
signature:
docs: docs/re/creature.md#creature-own-progress
related: BUG-1422, BUG-1868, BUG-1895
---

## Report

Queue a Creature reward while its guest avatar is unavailable. Open a different save in the same session and restore a wallet of 100 with an evolution bar of 150.

## Root cause

The pending amount lived for the entire network session and had no world identifier. The next available Creature avatar received that amount regardless of its save.

## Fix

Associate queued rewards with the world that earned them. Wait for a known destination before settling an identified reward, discard a different save's pending amount and keep same-world editor returns eligible.

## Verification

Native ASan/UBSan probe of the production progress handlers with a simulated game and network session.

- FAIL at `41a9c0d7` in `out/dec19/creature/before.log`. The new save received a pending 15-point evolution gain from the previous save.
- PASS with `2d199868` in `out/dec19/creature/after.log`. The new save remained at 100 DNA and 150 evolution. Same-world queued rewards still settled once.
- PASS in `tests/own_progress_tests.cpp`, `tests/dna_tests.cpp` and `tests/revive_tests.cpp`.

## History

- 2026-12-19. Reproduced, fixed and verified locally on `fix/stability-dec19`.
- 2026-12-19: released in 0.8.9.
