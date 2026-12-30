---
id: BUG-2185
title: A queued solo species event can outlive its guest slot in Creature Rivals
status: open
kind: desync
stage: Creature
reported: 2026-12-29
source: code review
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-0422, BUG-1527, BUG-2016
---

## Report
In Creature Rivals, a guest impresses a wild creature while the host is away.
On return the host accepts the guest's species event and queues its application
outside the frame. If the guest leaves before the callback, the event survives
and can modify a cleared or reassigned slot's species record.

## Root cause
mods/coop/social.cpp:3697-3737 queues a PendingSoloEntry with a numeric sender,
world and session/world generation. The social.games leave hook at 1989-2011
cleans g_pending and the solo deduplication set but skips g_pending_solo in both
forget and held. The deferred callback at 3659-3680 checks the world and generation
but accepts a now empty slot via host_world.h:187-190. A same-world replacement
also passes. The Rivals event handler at creature_rivals.cpp:2751-2800 uses
the slot to select the species table. Session glue calls forget_all on both
leave and join at session_glue.cpp:2090,1472.

## Fix
Open. Clear a departing player's pending solo entries in the player registry and
count them in held. Guard detached batches against slot reuse with a per-join
identity when applying them. Keep simultaneous events from other players.

## Verification
Compiled host_solo, the player registration, deferred callback and peer world
predicate in a native fixture. The Rivals adapter routed an impression to the real
PerPlayerSpeciesTables::record_impress. After two forget_all(1) calls the ordinary
queue retained only player 2 and held(1) was empty, yet one pending solo event
survived and raised slot 1 from zero impressions to one. Changing the world before
the next drain suppressed a second credit. Callback timing was simulated, without
running the game. Check a rapid leave and replacement in the live lab.

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
