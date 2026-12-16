---
id: BUG-1841
title: Creature: guest social meter arc stalls on Round 1 cached render target
status: open
kind: desync
stage: Creature
reported: 2026-12-16
source: YouTube 3p gameplay stream 9gfLj5tjmq8 (v0.8.8.4, 01:07:17, 02:08:02)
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
The guest's Creature social progress meter appeared stuck at its Round 1 fill across Rounds 2, 3, and 4 even while impressions succeeded, only jumping to full on win.

## Root cause
In SporeApp.exe SocialMeter::Paint (0x00E33370-0x00E334B0), when bar.pos == bar.hi and the cached bar render target at [m+0x144] (bar 0) or [m+0x1E8] (bar 1) is non-null, Paint skips arc redraw and blits the stale texture. mods/coop/social.cpp:914-935 (meter_push_arc) calls AddSegment + SetBar(1.0f) + EndStep atomically before Paint runs, so Round 1 caches its texture and Rounds 2+ never invalidate [m+0x144]/[m+0x1E8]. Secondary queue guards on g_meter_tasks.empty() at social.cpp:1023,2171,2220 and id == g_meter_npc at 2257 also dropped updates when close/open tasks overlapped.

## Fix
Planned for v0.8.8.5.

## Verification
Pending implementation and test runs.

## History
- 2026-12-16: filed from GitHub/Discord/stream forensic audit.
