---
id: BUG-1921
title: Disconnecting while downed charges the host instead of the guest wallet
status: fixed
kind: bug
stage: Creature
reported: 2026-12-19
source: Revive lifecycle audit following BUG-1472, BUG-1708 and BUG-1808
role: host
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 9767deb4, da758276
tests: tests/revive_tests.cpp
switch: none (native regression compared directly against the handlers at 47644c2e)
signature:
docs: docs/re/creature.md#creature-revive
related: BUG-1291, BUG-1472, BUG-1808, BUG-1922, BUG-1923
---

## Report

In Own Wallet, give the host 500 DNA and the guest 120. Disconnect the guest while its knockout is active. The host loses 25 DNA while the guest keeps all 120.

## Root cause

Session::drop_peer removes the peer before the leave callback. Looking up the departed player's wallet capability then returns false. The normal price path falls back to the capped shared charge against the host.

## Fix

Capture the guest key, world and wallet eligibility when accepting K_DOWN. On leave debit only the existing matching wallet. A missing private record cannot create a purse or drain the host. The normal shared mode still uses the capped pool charge.

## Verification

The native ASan/UBSan probe runs the knockout, leave and pricing handlers with a simulated session and game.

- FAIL on `47644c2e` in `out/dec19b/creature/before.log`. The host dropped from 500 to 475 and the guest stayed at 120.
- PASS with `9767deb4` in `out/dec19b/creature/after.log`. The host stayed at 500 and the guest paid 12 once, including when the leave callback ran twice. The shared-mode control still charged 25.
- PASS in `tests/revive_tests.cpp`, `tests/own_progress_tests.cpp` and `tests/dna_tests.cpp`.

## History
- 2026-12-19. Renamed the helper argument to avoid the Windows near macro when DNA includes the revive header. The Windows build passed in out/dec19b/build3.log.

- 2026-12-19. Reproduced and fixed locally on `fix/stability-dec19`.
- 2026-12-19: released in 0.8.9.
