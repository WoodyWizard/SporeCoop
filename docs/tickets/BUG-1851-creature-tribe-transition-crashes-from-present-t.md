---
id: BUG-1851
title: Creature, Tribe: transition crashes from Present()-time Tribe Rivals mutations and 60-300s black-screen vote stall
status: fixed
kind: crash
stage: Creature, Tribe
reported: 2026-12-16
source: YouTube 3p gameplay stream 9gfLj5tjmq8 (v0.8.8.4, 00:16:28, 02:44:35)
role: both
versions: 0.8.8.4
fixed_in: 0.8.8.5
branch:
commits: 650e07b3
tests: make test, stage_end_vote, rivals_creature, rivals_tribe
signature:
docs:
related:
---

## Report
Transitioning from Creature to Tribe crashed in Tribe Rivals or left players staring at a solid black waiting screen for 60-300 s after voting Ready.

## Root cause
(1) tribe_rivals.cpp:4261-4283 called host_ensure_assignments (form_npc_tribe/SetSpeciesSlot/SetChieftain), host_spawn_pack_pets (CreatureCreate/domesticate), and apply_guest_perspective synchronously inside Present() on frame 1 during the Tribe intro cinematic; (2) creature_rivals.cpp:3403-3449 native_transition_task lacked save_busy/cinematic/swap_settling/dead/brain_level guards; (3) vote.cpp:750-758,804,1063 did not include busy::kCinematic or kReasonCine1/kReasonCine2/kReasonModal in req_own_bits() for req_stage_end, stalling submit_tick() on the post-fade black screen for 60-300 s even after everyone voted Ready, and Creature Rivals ran a redundant stage-end vote after the race had already finished.

## Fix
Moved Tribe Rivals host_ensure_assignments, host_spawn_pack_pets, and apply_guest_perspective out of Present() into run_outside_frame gated on !world::cinematic_playing() + 2 s settle; guarded creature_rivals::native_transition_task on !save_busy/!cinematic/!swap_settling/!dead with brain bump if Guest won race; included busy::kCinematic and cine/modal pause reasons in vote.cpp req_own_bits() for req_stage_end and skipped redundant stage-end vote in finished Creature Rivals.

## Verification
- no-fail-run: observed live on 3p stream 9gfLj5tjmq8 (v0.8.8.4, 00:16:28 and 02:44:35).
- PASS make test and PASS stage_end_vote, rivals_creature, rivals_tribe in out/lab/20261216-170158.

## History
- 2026-12-16: filed from GitHub/Discord/stream forensic audit.
- 2026-12-16: fixed in 650e07b3 and verified for 0.8.8.5.
