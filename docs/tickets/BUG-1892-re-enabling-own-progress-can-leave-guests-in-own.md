---
id: BUG-1892
title: Re-enabling Own Progress can leave guests in Own Wallet for 100 seconds
status: fixed
kind: desync
stage: Cell, Creature
reported: 2026-12-19
source: Mode-switch audit following BUG-1469 and BUG-1868
role: host
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 52dfe33d, acd205ee
tests: tests/own_progress_tests.cpp
switch: none (native regression against the pre-fix source at 41a9c0d7)
signature:
docs: docs/re/creature.md#creature-own-progress
related: BUG-1469, BUG-1868
---

## Report

Disable Own Progress on a host at t=20 and enable it again at t=21 without disconnecting guests. The host resumes individual progression while guests can stay in Own Wallet for roughly 100 seconds.

## Root cause

The immediate disable message used a synthetic time 100 seconds in the future. The normal progress throttle saved that timestamp as its last send, suppressing the new active table.

## Fix

TableThrottle sends both mode transitions immediately using the real clock. Ordinary updates still observe the 250 ms change limit and the one-second heartbeat.

## Verification

Native ASan/UBSan probe of the production progress handlers with a simulated game and network session.

- FAIL at `41a9c0d7` in `out/dec19/creature/before.log`. The host sent the disabled table and suppressed the active table at t=21.
- PASS with `52dfe33d` in `out/dec19/creature/after.log`. The active table followed the disable message. The native unit test also covers a 100 ms toggle, heartbeat and clock reset.
- PASS in `tests/own_progress_tests.cpp`, `tests/dna_tests.cpp` and `tests/revive_tests.cpp`.

## History

- 2026-12-19. Reproduced, fixed and verified locally on `fix/stability-dec19`.
- 2026-12-19: released in 0.8.9.
