---
id: BUG-1843
title: Creature: simultaneous host/guest social collision and befriended Rogue immediate attack
status: fixed
kind: bug
stage: Creature
reported: 2026-12-16
source: YouTube 3p gameplay stream 9gfLj5tjmq8 (v0.8.8.4, 01:35:08, 02:23:51)
role: both
versions: 0.8.8.4
fixed_in: 0.8.8.5
branch:
commits: 650e07b3
tests: tests/npc_tests.cpp, creature_social_prompts, guest_pack_recruit
signature:
docs:
related:
---

## Report
When host and guest socialized near the same nest, prompts vanished mid-game; and an Aggressive Rogue attacked the guest immediately after showing 'Impressed!'.

## Root cause
(1) On same-NPC conflict, h_Post/host_prompt_tick did not coordinate g_host_social_npc vs g_games, and host_act:1671 sent K_RESULT(false) without erasing g_games; ai_target (npc.cpp:1637) swapped mpAvatar to nearby guest during host's active SocialPropose; same-nest NPCs in g_games were drafted as backup performers because o_NPCTickAI kept running. (2) Unpaused o_NPCTickAI let Aggressive Rogue (A246FA3F) accumulate combat aggro/mpTarget/stimuli during g_games; host_act:1722 erased g_games before deferred apply_success ran; apply_success (social.cpp:1352) ignored rel == 5 (where ApplyEvent(3) no-ops at 0xBA4B44) and never cleared residual combat stimuli (0x00080610) or mpTarget (+0xE7C).

## Fix
Exposed social::is_guest_social_npc and social::host_is_socializing_with; prevented ai_target swapping mpAvatar away from host during host SocialPropose; cleanly erased g_games on host/guest conflict, damage, or hostility; refused apply_success at rel == 5 without Siren Song; cleared combat stimuli (BT_ClearStimulus 0x00080610) and mpTarget after ApplyEvent(3) and held NPC until deferred apply finishes.

## Verification
- no-fail-run: observed live on 3p stream 9gfLj5tjmq8 (v0.8.8.4).
- PASS make test and PASS creature_social_prompts, guest_pack_recruit in out/lab/20261216-170158.

## History
- 2026-12-16: filed from GitHub/Discord/stream forensic audit.
- 2026-12-16: fixed in 650e07b3 and verified for 0.8.8.5.
