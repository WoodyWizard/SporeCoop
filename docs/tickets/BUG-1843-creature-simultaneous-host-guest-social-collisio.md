---
id: BUG-1843
title: Creature: simultaneous host/guest social collision and befriended Rogue immediate attack
status: open
kind: bug
stage: Creature
reported: 2026-12-16
source: YouTube 3p gameplay stream 9gfLj5tjmq8 (v0.8.8.4, 01:35:08, 02:23:51)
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
When host and guest socialized near the same nest, prompts vanished mid-game; and an Aggressive Rogue attacked the guest immediately after showing 'Impressed!'.

## Root cause
(1) On same-NPC conflict, h_Post/host_prompt_tick did not coordinate g_host_social_npc vs g_games, and host_act:1671 sent K_RESULT(false) without erasing g_games; ai_target (npc.cpp:1637) swapped mpAvatar to nearby guest during host's active SocialPropose; same-nest NPCs in g_games were drafted as backup performers because o_NPCTickAI kept running. (2) Unpaused o_NPCTickAI let Aggressive Rogue (A246FA3F) accumulate combat aggro/mpTarget/stimuli during g_games; host_act:1722 erased g_games before deferred apply_success ran; apply_success (social.cpp:1352) ignored rel == 5 (where ApplyEvent(3) no-ops at 0xBA4B44) and never cleared residual combat stimuli (0x00080610) or mpTarget (+0xE7C).

## Fix
Planned for v0.8.8.5.

## Verification
Pending implementation and test runs.

## History
- 2026-12-16: filed from GitHub/Discord/stream forensic audit.
