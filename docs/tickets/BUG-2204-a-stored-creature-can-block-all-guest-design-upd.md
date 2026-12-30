---
id: BUG-2204
title: A stored creature can block all guest design updates in Space
status: open
kind: desync
stage: Space
reported: 2026-12-29
source: Local campaign review, review/main-c4c41e0d
role: guest
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1669, BUG-1848, BUG-1867
---

## Report
In Space Together, a guest whose saved species line includes a Creature choice can edit a building or vehicle
locally and appear ready for sync, yet no updated row or bundle is sent while remaining in Space.

## Root cause
mods/coop/species_line.cpp:1062-1078 defers a nonzero stored Creature until in_host_planet_stage. The predicate
at 695-700 explicitly excludes Space. own_tick at 744-753 returns before processing any design if this
restoration remains pending. Meanwhile own_ready at 431 and set_design at 547-569 can succeed.
designs.cpp:738-751 treats this as a successful sync and remembers the new design.

## Fix
Open. Keep Creature restoration gated to the correct planet, but let independent design publication progress
during Space. Preserve the pending Creature identity without writing it to a different planet. Cover Space joins
with and without a stored creature and a return to a supported planet stage.

## Verification
A native fixture ran take_row, in_host_planet_stage, own_ready, set_design and own_tick with mock mode,
successful packing and counting send queues. A stored row containing a design and Creature 42 accepted a new
design but queued zero rows and zero bundles across 60 Space ticks. Entering Civ emitted one each. The same
stored design with Creature 0 emitted one each in Space. No live editor, real model packing or transport.

## History
- 2026-12-29: Opened during the campaign review of main at c4c41e0d.
