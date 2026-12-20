---
id: BUG-1896
title: First guest report after a queued reward sends pre-reward DNA and evolution
status: fixed
kind: desync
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
related: BUG-1469, BUG-1868, BUG-1895
---

## Report

Queue a 20 DNA hunt payment while the guest has no avatar. Return with a wallet of 100, an evolution bar of 150 and debt of 5. Compare the first outgoing report with the local game.

## Root cause

The guest collected its report snapshot before paying queued rewards and sent that snapshot afterwards. The host could persist the pre-payment state until another update arrived.

## Fix

Re-read the game after crediting a queued reward, including the brain level. Suppress a stale report if a cinematic delays payment or the fresh snapshot is unavailable. Consume the payment once even if the read fails.

## Verification

Native ASan/UBSan probe of the production progress handlers with a simulated game and network session.

- FAIL at `41a9c0d7` in `out/dec19/creature/before.log`. The local game held 115 DNA and 170 evolution while the first outgoing report carried 100 and 150.
- PASS with `2d199868` in `out/dec19/creature/after.log`. The first report carried 115 and 170. No pre-payment snapshot was sent during the cinematic.
- PASS in `tests/own_progress_tests.cpp`, `tests/dna_tests.cpp` and `tests/revive_tests.cpp`.

## History

- 2026-12-19. Reproduced, fixed and verified locally on `fix/stability-dec19`.
- 2026-12-19: released in 0.8.9.
