---
id: BUG-1840
title: Creature: social prompt names swap Dance (kind 2) and Charm (kind 3)
status: fixed
kind: bug
stage: Creature
reported: 2026-12-16
source: YouTube 3p gameplay stream 9gfLj5tjmq8 (v0.8.8.4, 01:05:55-02:08:15) and PatchData.package 0xD2FCB262 verification
role: guest
versions: 0.8.8.4
fixed_in: 0.8.8.5
branch:
commits: 650e07b3
tests: tests/npc_tests.cpp, creature_social_kinds
signature:
docs:
related:
---

## Report
During Creature stage socializing on v0.8.8.4, guest prompt toasts showed Charm when the NPC performed Dance (key 2) and Dance when the NPC performed Charm (key 3). Players following the toast pressed the wrong hotkey and got 0.1x mismatch credit.

## Root cause
Verified against Data/PatchData.package (group 0xD2FCB262) and SporeApp.exe AbilityBar_Column (0x00D48FA0): kind 1 = Sing (0x25, col 0), kind 2 = Dance (0x22, col 1), kind 3 = Charm (0x24, col 2), kind 4 = Pose (0x23, col 3). mods/coop/social_logic.h:249-250 swapped case 2 ("Charm") and case 3 ("Dance"), echoed in tests/npc_tests.cpp:1071-1072, tools/tests/coop_creature_social_kinds.py:5,31, mods/coop/social.cpp:673-674, and docs/re/creature.md:4779,4786.

## Fix
Swapped social_kind_name case 2 to Dance and case 3 to Charm in mods/coop/social_logic.h, updated unit test in tests/npc_tests.cpp, lab test KIND_NAME in tools/tests/coop_creature_social_kinds.py, and comments/docs in mods/coop/social.cpp and docs/re/creature.md.

## Verification
- no-fail-run: observed live on 3p stream 9gfLj5tjmq8 (v0.8.8.4) and binary-verified against Data/PatchData.package 0xD2FCB262 and SporeApp.exe 0x00D48FA0.
- PASS make test (tests/npc_tests.cpp) and PASS creature_social_kinds in out/lab/20261216-170158.

## History
- 2026-12-16: filed from GitHub/Discord/stream forensic audit.
- 2026-12-16: fixed in 650e07b3 and verified for 0.8.8.5.
