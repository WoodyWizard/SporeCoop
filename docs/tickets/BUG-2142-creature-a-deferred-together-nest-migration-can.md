---
id: BUG-2142
title: Creature: a deferred Together nest migration can use the next occupant of a guest slot
status: open
kind: desync
stage: Creature
reported: 2026-12-29
source: Local follow-up review and isolated regression checks
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-2023, BUG-2014
---

## Report
In Creature Together, the host can apply an old guest's nest migration using a replacement guest's position. The host forwards the move to the remaining players and skips the replacement, who never initiated the move.

## Root cause
The host may wait up to 60 seconds for a nest to stream in (nest.cpp:1472-1481, 1691-1704). PendingMigrate and DeferredMigrateTask retain the numeric slot. Their resets cover the world and session, but neither handles a player leaving (nest.cpp:15-51, 386-397, 1838-1876). Session::drop_peer frees that slot, and alloc_id returns the first free one (net/session.cpp:307-318, 796-807, 985). The host resolves the current occupant's puppet or latest position during the retry (nest.cpp:1489-1508, coop.cpp:3429-3445). A nearby replacement passes that check. The relay skips the original slot (nest.cpp:599-601, 1552), and the host calls JoinNestHerd at line 1576.

## Fix
Open. Cancel both a waiting migration and a queued callback owned by the departing player. Check a per-slot generation before applying queued work, or invalidate the matching task at leave and check validity in the callback. Preserve requests from other players and the original streaming timeout.

## Verification
Use the production message writer, migration handler, deferred queue, tick retry, slot allocator and lifecycle events with simulated positions, streaming and native calls. Start at t=10 with A in slot 1 and an observer in slot 2. Receive A's request before the nest is available. Remove A, fire player leave and retry at t=12 with the slot empty. Assign B to the first free slot, fire join and load the nest at t=20 with B 10 m away. B sends no request. Observed one host join call and one relay to slot 2. Both counts should be zero.

Keeping A produced one call and one relay. An empty slot, a replacement 200 m away and loading at t=71 each produced zero. Check the same sequence with three game instances and a guest swap, including each player's actual herd, before closing.

## History
- 2026-12-29: Opened from an isolated reproduction at c4c41e0d. Live gameplay remains unverified.
