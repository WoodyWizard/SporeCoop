---
id: BUG-1923
title: A downed disconnect assigns the revive cooldown to a slot placeholder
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
related: BUG-1632, BUG-1708, BUG-1808, BUG-1921
---

## Report

Disconnect a downed guest in slot 1 at t=100. The resulting 90-second revive cooldown is absent under the identity used when that guest rejoins.

## Root cause

The player key lookup ran after peer removal. Session::name_of then returned player1, so the cooldown was recorded under a generated placeholder instead of the guest's original identity.

## Fix

Keep the original cooldown key with the active knockout. Copy it before releasing the slot and store the cooldown under that key. The next player gets a cleared watch.

## Verification

The native ASan/UBSan probe runs the knockout, leave and pricing handlers with a simulated session and game.

- FAIL on `47644c2e` in `out/dec19b/creature/before.log`. The cooldown map contained name:player1 and lacked the departed player's stable key.
- PASS with `9767deb4` in `out/dec19b/creature/after.log`. The cooldown under the original key lasted until t=190. No placeholder entry remained.
- PASS in `tests/revive_tests.cpp`, `tests/own_progress_tests.cpp` and `tests/dna_tests.cpp`.

## History

- 2026-12-19. Reproduced and fixed locally on `fix/stability-dec19`.
- 2026-12-19: released in 0.8.9.
