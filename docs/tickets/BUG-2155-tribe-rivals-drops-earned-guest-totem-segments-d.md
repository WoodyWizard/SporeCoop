---
id: BUG-2155
title: Tribe Rivals drops earned guest totem segments during a pending save
status: open
kind: desync
stage: Tribe
reported: 2026-12-29
source: Local review of Tribe Rivals
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1587, BUG-2040, BUG-2090
---

## Report
A guest earns a new NPC alliance in Tribe Rivals. If the host has a save in progress at the deferred visual update, the relation still counts but its totem segment can be omitted permanently.

## Root cause
mods/coop/tribe_rivals.cpp:4752-4770 updates the tracked relation and queues a segment only at the transition into Allied. The deferred task at 1181-1194 clears all pending segments when world::save_busy() is true. That status is temporary (world.cpp:1104-1111). Later evaluations see an unchanged alliance and never schedule a replacement. The planner snapshots copy existing segments (tribe_buildings.cpp:1545-1559), so an absent host segment cannot be recovered by that path. A conquest also uses this queue at tribe_rivals.cpp:1764.

## Fix
Open. Preserve the pending segment while the world is temporarily busy. Drain from a later safe frame once saving ends. Keep the world and actor identity checks, validate the NPC reference, drop work for a departed player or changed world, and enforce the totem limit. Avoid polling the task queue recursively.

## Verification
An isolated C++ model used the production save_busy predicate, the alliance transition from host_eval_tick and the pending segment queue. The world requested a save at 10000 ms. With no save notification yet at 19999 ms, the queue held one segment before the callback and zero afterwards. The alliance counted once but no segment call occurred, even after eight further scans over 16 seconds.

At 20000 ms with no notification, or at 19999 ms with a notification already observed, the same sequence produced exactly one segment call. An expired NPC reference correctly yielded zero. The clock, relation input, scheduler, NPC liveness and final model call were simulated. Verify the actual guest totem on both games while a share save overlaps a new alliance.

## History
- 2026-12-29: Opened from the review of c4c41e0d with isolated controls.
