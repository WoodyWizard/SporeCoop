---
id: BUG-1845
title: Creature: guest packmates vanish past 130-250m, re-attach to host, turn invisible on editor exit, or clone host species
status: fixed
kind: desync
stage: Creature
reported: 2026-12-16
source: YouTube 3p gameplay stream 9gfLj5tjmq8 (v0.8.8.4, 01:54:24, 01:58:11, 02:14:14, 02:20:46, 02:39:20, 02:40:43)
role: both
versions: 0.8.8.4
fixed_in: 0.8.8.5
branch:
commits: 650e07b3
tests: tests/npc_tests.cpp, guest_pack_recruit, away_editor
signature:
docs:
related:
---

## Report
Guest packmates disappeared when far from host or trailing behind, ran over to follow the host, became invisible (shadow only) after editor visits, could recruit clones of host's nest species ('two grandpas'), and allied wilds auto-attached to an AFK guest.

## Root cause
(1) host_tick (npc.cpp:3357-3375) despawned guest's own packmates beyond 130 m relevance; (2) CreatureView_Update (0x00E8C140) computed LOD strictly from host camera, dropping guest packmates to LOD-0 simple physics beyond 250 m; (3) when guest's puppet briefly vanished, ai_target (npc.cpp:1552) returned nullptr so o_NPCTickAI ran BT_PosseFollow with mpAvatar = host; (4) unhooked CreatureGame_AfterEditor (0x00D40FA0), cHerd::AfterEditor (0x00C6D290), PosseSimulator_GrowMembers (0x00D52DF0), CreatureGame::OnModeEnter (0x00D444EB), and Ability_Use (0x00D1EA20) hid/shrank/sneaked guest packmates (AnimCreature+0x80 = 0, +0x135 = 0) on host and guest; (5) social.cpp:1304 allowed recruiting host's avatar_herd even when guest plays a different species; (6) npc.cpp:1630-1666 unconditionally swapped mpAvatar for friendly/allied wilds toward an AFK guest.

## Fix
Exempted guest's own packmates from 130 m relevance despawn with 90 m gentle tether catch-up; returned game::ai_skip_sentinel when owner puppet is transiently absent so packmates never sprint to host; hooked CreatureGame_AfterEditor, PosseSimulator_GrowMembers, CreatureGame_ReturnStateMachine, and CreatureView_Update to isolate host/guest packs and maintain LOD=2/alpha=1.0 past 250 m; blocked recruiting host avatar_herd species clones when guest plays a different species; prevented friendly/allied wilds auto-attaching to AFK guests > 15 s.

## Verification
- no-fail-run: observed live on 3p stream 9gfLj5tjmq8 (v0.8.8.4).
- PASS make test (tests/npc_tests.cpp) and PASS guest_pack_recruit, away_editor in out/lab/20261216-170158.

## History
- 2026-12-16: filed from GitHub/Discord/stream forensic audit.
- 2026-12-16: fixed in 650e07b3 and verified for 0.8.8.5.
