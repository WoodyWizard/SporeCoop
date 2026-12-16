---
id: BUG-1840
title: Creature: social prompt names swap Dance (kind 2) and Charm (kind 3)
status: open
kind: bug
stage: Creature
reported: 2026-12-16
source: YouTube 3p gameplay stream 9gfLj5tjmq8 (v0.8.8.4, 01:05:55-02:08:15) and PatchData.package 0xD2FCB262 verification
role: guest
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
During Creature stage socializing on v0.8.8.4, guest prompt toasts showed Charm when the NPC performed Dance (key 2) and Dance when the NPC performed Charm (key 3). Players following the toast pressed the wrong hotkey and got 0.1x mismatch credit.

## Root cause
Verified against Data/PatchData.package (group 0xD2FCB262) and SporeApp.exe AbilityBar_Column (0x00D48FA0): kind 1 = Sing (0x25, col 0), kind 2 = Dance (0x22, col 1), kind 3 = Charm (0x24, col 2), kind 4 = Pose (0x23, col 3). mods/coop/social_logic.h:249-250 swapped case 2 ("Charm") and case 3 ("Dance"), echoed in tests/npc_tests.cpp:1071-1072, tools/tests/coop_creature_social_kinds.py:5,31, mods/coop/social.cpp:673-674, and docs/re/creature.md:4779,4786.

## Fix
Planned for v0.8.8.5.

## Verification
Pending implementation and test runs.

## History
- 2026-12-16: filed from GitHub/Discord/stream forensic audit.
