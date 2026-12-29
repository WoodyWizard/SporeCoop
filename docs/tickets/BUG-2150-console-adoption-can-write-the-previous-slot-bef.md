---
id: BUG-2150
title: Console adoption can write the previous slot before the next store tick
status: open
kind: bug
stage: All
reported: 2026-12-29
source: Local follow-up review, December 29
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1499, BUG-2127, BUG-2140
---

## Report
Start with slot A open and a stored offline player. Switch the resolved key to B (same planet, another folder)
or make it temporarily unresolved. Dispatch coop.store adopt before the next store tick. A legacy Rivals handoff
can update A synchronously even though the command received B. Ordinary adoption can claim success and have its
queued write cancelled at the next tick. The test-only save command can likewise enqueue A when no slot
resolves.

## Root cause
The main command pump runs before the frame event (sporekit/d3d9hook.cpp:728-734, sdk/include/sporekit.h:208).
mods/coop/coop.cpp:3663-3669 resolves the key at command time but store.cpp:599-600 dispatches adoption without
that key. The guard at 471-475 tests the cached open store. The legacy branch at 526-533 writes it
synchronously. The save helper at 569-579 falls through to the cached store on an empty key. The later frame
refresh in coop.cpp:1323 can cancel an asynchronous write, but cannot retract a synchronous one. Unlike BUG-2140
this occurs with small valid stores and successful I/O.

## Fix
Open. Refuse adoption before any feature callbacks whenever the resolved key is empty or differs from the
verified open slot. Retry after the store and feature state agree. Reject unresolved test saves too. Exercise
both orders of command dispatch and tick, using two folders with the same planet name.

## Verification
Isolated C++ fixture with the command dispatcher through adopt, the STORE_ADOPT_ONLY implementation, production
StoreHost and in-memory session and writer. With game1/planet.spo open, passing game2/planet.spo or an empty key
to legacy adoption returned 0 and the parsed game1 image had the new owner. The unresolved case after tick
returned 1 with no write. Ordinary adoption before the B tick returned 0 and queued A, then the tick dropped one
write. Refreshing to empty B first returned 1. Both matching A controls changed A as requested. An unresolved
manual save before tick also returned 0 with A queued. No real saves were touched. Live transition timing
remains unverified.

## History
- 2026-12-29: Opened during the follow-up review of main at c4c41e0d.
