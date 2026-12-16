---
id: BUG-1848
title: Creature: saved Rivals worlds revert guests to host species and auto-trigger rank #2 finish with 300s countdown
status: open
kind: desync
stage: Creature
reported: 2026-12-16
source: YouTube 3p gameplay stream 9gfLj5tjmq8 (v0.8.8.4, 00:04:33)
role: guest
versions: 0.8.8.4
fixed_in:
branch:
commits:
tests:
signature:
docs:
related:
---

## Report
Reloading a saved Creature Rivals world spawned Guest 1 as the host's species and immediately triggered 'finished Creature stage (#2)' with a 300 s catch-up countdown.

## Root cause
Four stacked bugs: (1) creations.cpp:1629-1665 checked global choices.ini 00000000 before per-world world_record(k, w); (2) species_line.cpp:851-868 take_row() dropped row.creature from kStored; (3) creature_rivals.cpp:2452-2522 guest_guard_starter_species() fired before own_progress::guest_synced() and overwrote global choices.ini with 00000000; (4) own_progress.cpp:311 omitted Feature::opened, and on has == 0 (own_progress.cpp:868-886) guest kept host's Brain Level 4 from the save file and reported brain_level = 4 to host.

## Fix
Planned for v0.8.8.5.

## Verification
Pending implementation and test runs.

## History
- 2026-12-16: filed from GitHub/Discord/stream forensic audit.
