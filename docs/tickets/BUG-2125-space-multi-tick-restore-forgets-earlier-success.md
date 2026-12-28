---
id: BUG-2125
title: Space: multi-tick restore forgets earlier successes and failures
status: open
kind: bug
stage: Space
reported: 2026-12-27
source: Local follow-up review and isolated regression checks
role: guest
versions: 0.8.14 (main at 99cfca9b)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1151, BUG-1578
---

## Report
A restore split by a temporary wait can omit earlier failures from its final reply. Retrying the first batch can also run previously completed colony operations again.

## Root cause
The restore task recreates the failed list on every invocation and clears g_restored_in_epoch until completion (space_map.cpp:1106-1109). Only the waiting subset survives to the next pass. Lines 1137-1147 send the last pass of failures.

## Fix
Open. Keep per-batch failures and completed planets across passes. Clear them only for a new transfer or world and return a consistent result on a repeated batch.

## Verification
In a 200-item first batch let planet 20 fail and 10 wait, then complete 10. The isolated guest reply reported zero failures. With one temporary wait followed by success only one of 200 IDs remained tracked. Replaying the first batch of a 201-planet restore produced 401 colony calls versus 201 for the split pass without replay.

## History
- 2026-12-27: Opened during follow-up review of main at 99cfca9b. No live gameplay verification or fix yet.
