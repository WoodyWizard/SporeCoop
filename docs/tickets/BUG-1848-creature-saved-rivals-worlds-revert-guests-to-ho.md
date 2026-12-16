---
id: BUG-1848
title: Creature: saved Rivals worlds revert guests to host species and auto-trigger rank #2 finish with 300s countdown
status: fixed
kind: desync
stage: Creature
reported: 2026-12-16
source: YouTube 3p gameplay stream 9gfLj5tjmq8 (v0.8.8.4, 00:04:33)
role: guest
versions: 0.8.8.4
fixed_in: 0.8.8.5
branch:
commits: 650e07b3
tests: make test, rivals_creature, own_progress_store, own_progress_creature
signature:
docs:
related:
---

## Report
Reloading a saved Creature Rivals world spawned Guest 1 as the host's species and immediately triggered 'finished Creature stage (#2)' with a 300 s catch-up countdown.

## Root cause
Four stacked bugs: (1) creations.cpp:1629-1665 checked global choices.ini 00000000 before per-world world_record(k, w); (2) species_line.cpp:851-868 take_row() dropped row.creature from kStored; (3) creature_rivals.cpp:2452-2522 guest_guard_starter_species() fired before own_progress::guest_synced() and overwrote global choices.ini with 00000000; (4) own_progress.cpp:311 omitted Feature::opened, and on has == 0 (own_progress.cpp:868-886) guest kept host's Brain Level 4 from the save file and reported brain_level = 4 to host.

## Fix
Consulted per-world worlds.ini before global 00000000 in creations::mine(), restored row.creature in species_line::take_row(), gated guest_guard_starter_species on own_progress::guest_synced() and no world_record using session-only reset, wired Feature::opened in own_progress.cpp, and reset guest local brain_level/bar/DNA to 0 on has == 0 in Rivals/own_progress.

## Verification
- no-fail-run: observed live on 3p stream 9gfLj5tjmq8 (v0.8.8.4, 00:04:33).
- PASS make test and PASS rivals_creature, own_progress_store, own_progress_creature in out/lab/20261216-170158.

## History
- 2026-12-16: filed from GitHub/Discord/stream forensic audit.
- 2026-12-16: fixed in 650e07b3 and verified for 0.8.8.5.
