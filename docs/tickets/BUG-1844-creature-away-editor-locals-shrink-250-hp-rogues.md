---
id: BUG-1844
title: Creature: away-editor locals shrink 250 HP Rogues to 16 HP, wipe wilds, and resurrect dead guest packmates
status: fixed
kind: desync
stage: Creature
reported: 2026-12-16
source: YouTube 3p gameplay stream 9gfLj5tjmq8 (v0.8.8.4, 01:26:49, 01:29:16, 02:27:40, 02:37:47)
role: guest
versions: 0.8.8.4
fixed_in: 0.8.8.5
branch:
commits: 650e07b3
tests: tests/npc_tests.cpp, away_editor
signature:
docs:
related:
---

## Report
When the host entered Creature Editor, guest's 250 HP Rogue packmate shrank to 16-18 HP or disappeared, nearby wild creatures vanished/reset, and a packmate killed while host was away resurrected after guest F9 evolution.

## Root cause
AwaySnap (npc.cpp:4261-4267) omitted max_health, scale, tuning, alpha, age, and host_id. away_locals() (npc.cpp:4369-4422) clamped HP against 16-18 HP before restoring tuning, overwrote c+0xE84 with avatar_tuning (+0x340 == 0), used local_species instead of host_species fallback, dropped non-nest wilds at npc.cpp:4338, and never reported away-play packmate deaths back to host. On host, unwrapped CreatureGame_AfterEditor/PosseSimulator_GrowMembers also shrank/healed guest packmates in mPosseMembers.

## Fix
Extended AwaySnap with max_health, scale, tuning, alpha, age, and host_id; updated away_locals() to use creations::host_species fallback, apply tuning_of_key before HP clamp, restore herd+0x154/scale/alpha/age, temporarily set +0xE68 across a_PosseAdd, preserve nearby non-nest wilds/Rogues, and report away-play local packmate deaths back to host on return.

## Verification
- no-fail-run: observed live on 3p stream 9gfLj5tjmq8 (v0.8.8.4).
- PASS make test and PASS away_editor in out/lab/20261216-170158.

## History
- 2026-12-16: filed from GitHub/Discord/stream forensic audit.
- 2026-12-16: fixed in 650e07b3 and verified for 0.8.8.5.
