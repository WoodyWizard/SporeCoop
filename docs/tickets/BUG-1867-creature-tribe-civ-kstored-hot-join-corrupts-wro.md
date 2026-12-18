---
id: BUG-1867
title: Creature, Tribe, Civ: kStored hot-join corrupts wrong planet and Tribe/Civ Rivals still hit 60s black-screen vote stall and 0s post-cinematic settle
status: open
kind: desync
stage: Creature, Tribe, Civ
reported: 2026-12-17
source: Deep binary-truth & UX audit on v0.8.8.5 (9901af49, regressions of BUG-1848/BUG-1851)
role: both
versions: 0.8.8.5
fixed_in:
branch:
commits:
tests:
signature:
docs:
related:
---

## Report
Hot-joining from another planet wrote host's stored creature into the wrong planet record; Tribe Rivals mutations fired 0s after intro cinematic ended; Tribe Rivals and Civ Rivals still hit redundant 60s black-screen stage-end votes.

## Root cause
(1) species_line.cpp:866-873 lacked !own_world::elsewhere() check and did not clear stale g_stored_creature when n==0; (2) tribe_rivals.cpp:1933-1940 stamped g_stage_entered_at before intro cinematic ended and SK_STATE queued guest_hut_sync_task without settle/save_busy checks; (3) vote.cpp:1175 only skipped redundant stage-end vote for kCreature, overwrote g_req_own_stage_end before !g_vote.active, and masked kCinematic before end_cine.

## Fix
Planned for v0.8.8.6.

## Verification
Pending implementation and test runs.

## History
- 2026-12-17: filed from v0.8.8.5 binary-truth and UX deep audit.
