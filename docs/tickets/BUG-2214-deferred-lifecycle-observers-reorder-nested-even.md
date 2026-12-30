---
id: BUG-2214
title: Deferred lifecycle observers reorder nested events ahead of earlier queued transitions
status: open
kind: bug
stage: All
reported: 2026-12-29
source: Local lifecycle architecture review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests: dispatch.py (isolated source probe)
signature:
docs:
related: BUG-1141, BUG-1533
---

## Report
The lifecycle API promises FIFO handling of reentrant events. An observer posts two joins and the first join
posts a third. Merely deferring the original observer changes the observed order from 1, 2, 3 to 1, 3, 2. This
is a dispatcher contract failure under synthetic subscribers. No specific player-visible ordering failure is
claimed.

## Root cause
mods/coop/lifecycle.h:180-181 documents FIFO. fire at 324-340 drains one growing list. In contrast, pump_game
at 358-374 moves the list aside and calls fire separately for each original item. The first call drains its
descendants before the second original item is dispatched. tests/core_tests.cpp:504-509 and 553 onward check
delayed dispatch and reentrancy separately.

## Fix
Open. Use the same queue drain for both entry points. Process an event appended during a drain behind all
previously queued entries. Preserve the game permission attached to each event and the existing non-recursive
observer contract.

## Verification
Native C++ fixture compiled against lifecycle.h. A world observer posts joins 1 and 2 through fire_player. The
immediate join observer for 1 posts join 3. With game_ok=true the order is 123. With game_ok=false followed by
pump_game it is 132. Both queues finish empty. Only the initial dispatch mode changes.

## History
- 2026-12-29: Opened during architecture review of main at c4c41e0d.
