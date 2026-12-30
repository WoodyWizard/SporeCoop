---
id: BUG-2170
title: Saving offline progress can evict the current player at the world record limit
status: open
kind: bug
stage: All
reported: 2026-12-29
source: Local systems review, December 29
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1149, BUG-1469
---

## Report
With own progress enabled, open a world containing the host and 63 historical guests. One new guest reports Cell
food 345. A save followed by a fresh parse can lose the active guest while retaining all 63 offline guests.
Repeated eviction and reinsertion of offline rows can also discard unrelated feature records for multiple
players in one collection.

## Root cause
mods/coop/own_progress.cpp:304-332 imports offline rows. recs_save at 334-350 then writes every sane record in
sorted key order with the same current time. player_store.h:439-447 refreshes seen even for an unchanged record,
and prunes immediately on each insertion. Its prune at 580-590 removes a whole player. A pruned guest still
present in g_recs can be inserted again later in the same loop with progress only. When every remaining guest
has the same timestamp, key order wins over recent participation. This breaks the oldest-first policy at
player_store.h:47.

## Fix
Open. Track actual activity independently of collection. Skip unchanged offline records, preserve other features
and stage the final roster before pruning once. Protect connected guests. Cover both key orders and multiple
features at the capacity boundary, including a second save after reload.

## Verification
A host fixture exercised recs_load, host_record, recs_save and the production store serializer/parser with a
host and 63 offline guest records for the same world. Each offline guest had progress and one synthetic marker
for another feature. For an active guest sorting first and ages increasing with key, the parsed result had 64
rows, no active progress and zero of 63 markers. Reversing the ages still lost the active row but retained 62
markers. At 62 offline guests, food 345 survived. Inserting only the active update at capacity retained 345 and
62 markers while removing the oldest guest. This isolates the progress collector. A full multi-feature save and
live gameplay were not run.

## History
- 2026-12-29: Opened during the systems review of main at c4c41e0d.
