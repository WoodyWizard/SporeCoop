---
id: BUG-1841
title: Creature: guest social meter arc stalls on Round 1 cached render target
status: fixed
kind: desync
stage: Creature
reported: 2026-12-16
source: YouTube 3p gameplay stream 9gfLj5tjmq8 (v0.8.8.4, 01:07:17, 02:08:02)
role: guest
versions: 0.8.8.4
fixed_in: 0.8.8.5
branch:
commits: 650e07b3
tests: tests/npc_tests.cpp, creature_social_midstate
signature:
docs:
related:
---

## Report
The guest's Creature social progress meter appeared stuck at its Round 1 fill across Rounds 2, 3, and 4 even while impressions succeeded, only jumping to full on win.

## Root cause
In SporeApp.exe SocialMeter::Paint (0x00E33370-0x00E334B0), when bar.pos == bar.hi and the cached bar render target at [m+0x144] (bar 0) or [m+0x1E8] (bar 1) is non-null, Paint skips arc redraw and blits the stale texture. mods/coop/social.cpp:914-935 (meter_push_arc) calls AddSegment + SetBar(1.0f) + EndStep atomically before Paint runs, so Round 1 caches its texture and Rounds 2+ never invalidate [m+0x144]/[m+0x1E8]. Secondary queue guards on g_meter_tasks.empty() at social.cpp:1023,2171,2220 and id == g_meter_npc at 2257 also dropped updates when close/open tasks overlapped.

## Fix
Cleared and released cached bar render targets [m+0x144] and [m+0x1E8] in meter_push_arc and win op before meter_redraw_bars, added meter_effective_npc/meter_target_npc across meter_tick/K_PROMPT/K_PROGRESS/K_RESULT, and gated Impressing toast on id == g_engaged.

## Verification
- no-fail-run: observed live on 3p stream 9gfLj5tjmq8 (v0.8.8.4) and binary-verified in SocialMeter::Paint (0x00E33370-0x00E334B0).
- PASS make test (tests/npc_tests.cpp) and PASS creature_social_midstate in out/lab/20261216-170158.

## History
- 2026-12-16: filed from GitHub/Discord/stream forensic audit.
- 2026-12-16: fixed in 650e07b3 and verified for 0.8.8.5.
