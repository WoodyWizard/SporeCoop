---
id: BUG-2205
title: Avatar FX sends a keyed start without its matching stop once 64 keys are tracked
status: open
kind: desync
stage: Creature, Adventure
reported: 2026-12-29
source: code review
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1049, BUG-1252, BUG-1761
---

## Report
After the local avatar has accumulated 64 distinct outstanding effect keys,
send a new pool-1 effect and its stop. The start is transmitted and the stop
is silently skipped. A looping effect can remain visible on partner puppets.
This does not require a saturated rate limiter or a full event queue.

## Root cause
mods/coop/effects.cpp:217-222 limits the sent key table to 64. process_local
at 1069-1098 skips registration for a new key when full but still sends the
start. The corresponding stop at 1040-1047 returns before reaching the
stop-always rule. Pool-1/2 starts at 1941-1945 do not receive the timeout
assigned to keyed pool-3 effects at 1968-1970. The NPC mirror relay has a
separate table and eviction handling.

## Fix
Open. Guarantee stop capacity before relaying a new keyed start. Either retire
a tracked effect with an explicit stop or skip the untrackable start. Preserve
independent key namespaces and keep the hook path bounded.

## Verification
Compiled the actual LocalEffect callback, ring, process_local, rate limiter,
event record and wire writer with a synthetic avatar and a packet sink. Starting
one new pool-1 key every 100 ms and draining each event produced 64 starts and
one stop for key 64. At 65 keys there were 65 starts and no stop for key 65.
Queue and rate drops were zero throughout. This demonstrates the sender edge.
The number of outstanding keys in normal play and visible loop duration have
not been measured in the game.

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
