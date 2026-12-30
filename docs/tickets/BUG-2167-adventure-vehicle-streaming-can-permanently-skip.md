---
id: BUG-2167
title: Adventure vehicle streaming can permanently skip every vehicle after the first sixteen
status: open
kind: desync
stage: Adventure
reported: 2026-12-29
source: Local gameplay review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1653, BUG-2100
---

## Report
In a scene with more than sixteen eligible scenario vehicles and a stable object order, the vehicles beyond
position sixteen never receive movement updates via K_VEHICLES. The affected identities depend on list order.

## Root cause
leader_stream_vehicles in adventure.cpp:4287-4349 starts each gather at the beginning of the game object list
and returns false after reaching ext::kMaxVehiclesPerBatch (16). game.cpp:581-616 stops iteration on false. Each
send emits a single batch and there is no continuation between sends. VehicleBatch in
adventure_logic.h:2839-2873 limits the wire payload per message. The SyncVehicles path in adventure.cpp:471-496
also truncates merged work to one batch, so splitting the sender by itself could still drop samples before a
drain.

## Fix
Open. Rotate the starting point across sends or handle multiple bounded batches without losing distinct
identities during native queue coalescing. Cover stable lists and churn, retaining the existing message limit
and death handling.

## Verification
An isolated check ran the extracted leader_stream_vehicles with simulated object enumeration, eligible spatial
objects, no combatants and the production VehicleBatch writer and reader. Over 100 eligible sends with changing
positions, 16 of 16 vehicles received all 100 samples. With 17 vehicles, vehicle 17 got zero samples and vehicle
1 got 100. Reversing the list gave vehicle 17 all 100 and vehicle 1 none. With 24 vehicles only 16 identities
appeared. This establishes the stream limit under a stable order. The fixture did not test native scene
capacity, actual ordering or a follower's rendering in game.

## History
- 2026-12-29: Opened from the local review of c4c41e0d. No live game test yet.
