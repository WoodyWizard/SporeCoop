---
id: BUG-1842
title: Creature: guest social prompts drop keys on cooldown/range mismatch and allow neutral wilds to walk away
status: fixed
kind: bug
stage: Creature
reported: 2026-12-16
source: YouTube 3p gameplay stream 9gfLj5tjmq8 (v0.8.8.4, 01:05:55, 01:24:59, 02:08:15)
role: both
versions: 0.8.8.4
fixed_in: 0.8.8.5
branch:
commits: 650e07b3
tests: tests/npc_tests.cpp, creature_social_prompts
signature:
docs:
related:
---

## Report
Pressing key 1 on 'Answer it: Sing' frequently did nothing on guest (no animation, no reply, no feedback), and neutral/yellow wild creatures walked away before or during guest socializing.

## Root cause
Three causes broke guest replies: (1) host_act (social.cpp:1710) fired the next prompt after 0.9 s, shorter than Sing's 2.0 s cooldown and ~2.4 s anim lock ([av+0xE8C] != -1), causing play_ability to fail silently; (2) host_engage (18 m) and host_act (16 m) exceeded guest act_index's silent 12 m cap (social.cpp:739); (3) social_ability scanned abilities linearly instead of checking AbilityBar_ptr row 0. For walking-away wilds: h_NPCTickAI (game.cpp:1449-1486) never paused BT for NPCs in g_games, lent HostAvatar->+0xE84 to guest_puppet without setting kAvatarBit (0x200) for GetRelationship (0xBA4358), and had no pre-engage hold while guest walked up and played greeting anim 0xB4212A07.

## Fix
Paced host next-prompt wait to puppet [pup+0xE8C] == -1 bounded [1.2, 2.6] s, topped up guest social cooldowns on K_PROMPT, aligned guest act range to 16 m with retry on finishing social anim and Move closer toast, preferred AbilityBar_ptr row 0 in social_ability, added K_PRE_ENGAGE soft hold, skipped o_NPCTickAI for guest social NPCs in game.cpp, and set/restored kAvatarBit (0x200) during h_NPCTickAI puppet swap.

## Verification
- no-fail-run: observed live on 3p stream 9gfLj5tjmq8 (v0.8.8.4).
- PASS make test (tests/npc_tests.cpp) and PASS creature_social_prompts in out/lab/20261216-170158.

## History
- 2026-12-16: filed from GitHub/Discord/stream forensic audit.
- 2026-12-16: fixed in 650e07b3 and verified for 0.8.8.5.
