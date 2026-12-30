---
id: BUG-2190
title: Rivals loads an old alliance breakup into a different saved campaign
status: open
kind: bug
stage: All
reported: 2026-12-29
source: Local campaign review, review/main-c4c41e0d
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1579, BUG-1817
---

## Report
Two Rivals campaigns have the same pair of allied players. In A one ally starts a breakup. If the host opens
saved B in that session before the countdown expires, B can inherit the breakup and switch to War even though B
contained an intact alliance.

## Root cause
mods/coop/rivals.cpp:765-792 resets several systems for a different saved world but leaves g_state.rel intact.
At 519-537 matching relations skip set(), preserving A's pending notice, and the existing notice blocks B's
restore. The broadcast copies this notice into B's persistence snapshot at 303-314. The normal tick at 1532-1539
escalates it. The fresh-world path at 745 already resets relations.

## Fix
Open. Clear live relationship state on confirmed campaign switches before applying the destination's stored
pairs and notices. Keep a pending notice only in its own campaign. Add a control for a destination with its own
different countdown.

## Verification
A native fixture loaded a real encoded Rivals record through disk_load_if_opened and
apply_persisted_for_present_players with an in-memory store, simulated clock and roster. Loading B from reset
state kept both players allied through t=161. Beginning a break in A at t=100 and switching to the same B at
t=110 copied a 50-second notice to B's in-memory snapshot. At t=161 the pair was at war. No game or disk save
was involved.

## History
- 2026-12-29: Opened during the campaign review of main at c4c41e0d.
