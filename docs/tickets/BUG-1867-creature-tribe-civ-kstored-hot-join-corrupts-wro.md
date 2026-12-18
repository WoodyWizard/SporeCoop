---
id: BUG-1867
title: Creature, Tribe, Civ: kStored hot-join corrupts wrong planet and Tribe/Civ Rivals still hit 60s black-screen vote stall and 0s post-cinematic settle
status: fixed
kind: desync
stage: Creature, Tribe, Civ
reported: 2026-12-17
source: Deep binary-truth & UX audit on v0.8.8.5 (9901af49, regressions of BUG-1848/BUG-1851)
role: both
versions: 0.8.8.5
fixed_in: 0.8.8.6
branch:
commits: 3a2d1fd9
tests: make test, stage_end_vote, rivals_tribe, rivals_civ, rivals_creature
signature:
docs:
related:
---

## Report
Hot-joining from another planet wrote host's stored creature into the wrong planet record; Tribe Rivals mutations fired 0s after intro cinematic ended; Tribe Rivals and Civ Rivals still hit redundant 60s black-screen stage-end votes.

## Root cause
(1) species_line.cpp:866-873 lacked !own_world::elsewhere() check and did not clear stale g_stored_creature when n==0; (2) tribe_rivals.cpp:1933-1940 stamped g_stage_entered_at before intro cinematic ended and SK_STATE queued guest_hut_sync_task without settle/save_busy checks; (3) vote.cpp:1175 only skipped redundant stage-end vote for kCreature, overwrote g_req_own_stage_end before !g_vote.active, and masked kCinematic before end_cine.

## Fix
Guarded species_line::kStored on in_host_planet_stage() and cleared stale g_stored_creature when empty in mods/coop/species_line.cpp; anchored Tribe Rivals post-cinematic settle timer to actual cinematic completion with save_busy checks in mods/coop/tribe_rivals.cpp; and extended finished-Rivals stage-end vote bypass to Tribe/Civ Rivals while fixing g_req_own_stage_end clobber and kCinematic end_cine ordering in mods/coop/vote.cpp.

## Verification
- no-fail-run: verified directly in mods/coop/species_line.cpp, mods/coop/tribe_rivals.cpp, and mods/coop/vote.cpp on v0.8.8.5 (9901af49).
- PASS make test and PASS stage_end_vote, rivals_tribe, rivals_civ, rivals_creature in out/lab/20261217-214350.

## History
- 2026-12-17: filed from v0.8.8.5 binary-truth and UX deep audit.
- 2026-12-17: fixed in 3a2d1fd9 and verified for 0.8.8.6.
