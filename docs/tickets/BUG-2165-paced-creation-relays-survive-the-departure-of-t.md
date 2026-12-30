---
id: BUG-2165
title: Paced creation relays survive the departure of their owner
status: open
kind: desync
stage: All
reported: 2026-12-29
source: Local review of creation relay queues
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-0076, BUG-1745
---

## Report
A guest's creature selection can still be delivered to another guest after the sender leaves. A replacement taking that player ID can be associated with the previous selection until its own appearance arrives. The stale relay also runs when the slot remains vacant.

## Root cause
creations.cpp:5759-5765 stores a player's bundle and enqueues it per recipient. Pacing can leave the bundle in g_bundle_out_q[observer] until that recipient's reliable backlog falls (3132-3149, 3180-3214, 5553-5554). The leave handler removes stored, applied and in-progress data by owner, but removes outgoing queues only by destination (5790-5823). The join handler at 5769-5785 also clears only the newcomer's destination queue. The old data can therefore be sent after the reliable leave and join notifications. The guest dispatches the old owner ID through the player apply queue (4080-4171).

## Fix
Open. When an owner leaves, also filter that player's pending creation relays from every destination. Distinguish player-owned kinds from host design messages where owner denotes model kind. Keep unrelated owners, the existing destination cleanup and same-owner coalescing. Cover the three-player case with delayed sending.

## Verification
Native C++ fixture using the production pack and unpack routines, player relay path, queue, leave and join handlers, sender, receiver and deferred apply routing. Use A in slot 1 and observer 2. At 100 ms RTT with 160 pending reliable messages to the observer, queue a premade-style creature selection with instance 111. Let A leave, join B in slot 1, then drain the observer queue. Host storage was cleared, but one late relay still reached the observer apply callback for slot 1 with instance 111. With 159 pending messages the early selection was removed on leave. If B sent 222 before drain, only 222 arrived. Removing the destination instead dropped the relay. The session backlog, roster and native model registration were simulated. The on-screen appearance remains to be verified.

## History
- 2026-12-29: Opened during the isolated review of c4c41e0d.
