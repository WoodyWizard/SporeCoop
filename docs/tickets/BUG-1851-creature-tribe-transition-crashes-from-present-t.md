---
id: BUG-1851
title: Creature, Tribe: transition crashes from Present()-time Tribe Rivals mutations and 60-300s black-screen vote stall
status: open
kind: crash
stage: Creature, Tribe
reported: 2026-12-16
source: YouTube 3p gameplay stream 9gfLj5tjmq8 (v0.8.8.4, 00:16:28, 02:44:35)
role: both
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
Transitioning from Creature to Tribe crashed in Tribe Rivals or left players staring at a solid black waiting screen for 60-300 s after voting Ready.

## Root cause
(1) tribe_rivals.cpp:4261-4283 called host_ensure_assignments (form_npc_tribe/SetSpeciesSlot/SetChieftain), host_spawn_pack_pets (CreatureCreate/domesticate), and apply_guest_perspective synchronously inside Present() on frame 1 during the Tribe intro cinematic; (2) creature_rivals.cpp:3403-3449 native_transition_task lacked save_busy/cinematic/swap_settling/dead/brain_level guards; (3) vote.cpp:750-758,804,1063 did not include busy::kCinematic or kReasonCine1/kReasonCine2/kReasonModal in req_own_bits() for req_stage_end, stalling submit_tick() on the post-fade black screen for 60-300 s even after everyone voted Ready, and Creature Rivals ran a redundant stage-end vote after the race had already finished.

## Fix
Planned for v0.8.8.5.

## Verification
Pending implementation and test runs.

## History
- 2026-12-16: filed from GitHub/Discord/stream forensic audit.
