---
id: BUG-2201
title: Shared notices attribute prior spending to the next player in the same slot
status: open
kind: bug
stage: All
reported: 2026-12-29
source: Local module review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-0696, BUG-1885
---

## Report
When a guest leaves and a new player uses the same slot within ten seconds, a co-op notification can attribute
the departing guest's spending to the replacement. This is about the activity feed. It does not demonstrate an
incorrect monetary balance.

## Root cause
mods/coop/shared.cpp:324-347 keys a ten-second batch by slot, resource and sign, updates its name on each
contribution, and carries the old value forward. The leave handler at 484-489 erases only acknowledgements. The
join path at 422-435 resets the host sampling state but preserves outstanding notice sums. Both the host and
guests call say_cause at 740, 776 and 782.

## Fix
Open. Flush or retire pending notices for a departing slot before reusing it, including its throttling
timestamp. Keep the actual shared balance and ledger separate from this display cleanup.

## Verification
Production say_cause, flush_causes, on_player_leave and on_player_join ran with simulated player names and a
recording feed. After a first 25-unit notice, queue 40 more, leave, then let the replacement spend 60. Same slot
reported 100 for the replacement. A different slot reported 60 and 40 under the correct names. The
acknowledgement was cleared in both cases.

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
