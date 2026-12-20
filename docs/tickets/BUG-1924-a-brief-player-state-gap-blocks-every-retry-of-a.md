---
id: BUG-1924
title: A brief player-state gap blocks every retry of a Creature knockout
status: fixed
kind: bug
stage: Creature
reported: 2026-12-19
source: Revive lifecycle audit following BUG-1472, BUG-1708 and BUG-1808
role: host
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 69259aa6
tests: tests/revive_tests.cpp
switch: none (native regression compared directly against the handlers at 47644c2e)
signature:
docs: docs/re/creature.md#creature-revive
related: BUG-1472, BUG-1708, BUG-1808, BUG-1923
---

## Report

Open a guest knockout and withhold fresh player positions for over two seconds. Resume positions and retry K_DOWN with the same knockout number. The guest could stay down until its 70-second local fallback even when a partner was standing beside it.

## Root cause

The host's peer list excludes states older than two seconds. The missing-state branch closed the watch but kept its number. Every same-number retry was rejected as a duplicate. A subsequent transport timeout also missed the active knockout fee and cooldown.

## Fix

Mark this watch as interrupted. A matching player, world and knockout can resume its original timer until the guest fallback deadline. Restart proximity credit from zero. Explicit cancellation closes the interruption. A disconnect during this interval still settles the guest account.

## Verification

The native ASan/UBSan probe runs the knockout, leave and pricing handlers with a simulated session and game.

- FAIL on `47644c2e` in `out/dec19b/creature/before.log`. The repeated knockout stayed inactive and a timeout after the state gap skipped the wallet fee and cooldown.
- PASS with `69259aa6` in `out/dec19b/creature/after.log`. The retry at t=113 restored the original t=110 start. Cancellation during the gap prevented a late restart. A timed-out guest paid its own fee and retained its cooldown.
- PASS in `tests/revive_tests.cpp`, `tests/own_progress_tests.cpp` and `tests/dna_tests.cpp`.

## History

- 2026-12-19. Reproduced and fixed locally on `fix/stability-dec19`.
- 2026-12-19: released in 0.8.9.
