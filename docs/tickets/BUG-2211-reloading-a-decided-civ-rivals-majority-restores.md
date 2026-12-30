---
id: BUG-2211
title: Reloading a decided Civ Rivals majority restores a full catch-up timer
status: open
kind: bug
stage: Civ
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
related: BUG-2021, BUG-2097
---

## Report
A Civ Rivals player reaches the required majority and starts the shortened 20-second wrap-up. Saving and
reopening the campaign with both players present and only the winner ranked can restart the full default
300-second catch-up. This can delay the Space transition unless trailing players skip.

## Root cause
mods/coop/rivals.cpp:2005-2015 caps the initial Civ majority timer. The saved record contains the rank at
284-285. Restore uses the configured duration at 558-564 and rivals_logic.h:2191-2195 starts it without the
original cap. civ_rivals.cpp:4907-4933 updates progress but skips reporting an existing rank, and
rivals.cpp:1998-2000 also short-circuits a ranked player. Active catch-up blocks advance at
civ_rivals.cpp:5162-5167.

## Fix
Open. Persist enough race state to restore the remaining effective duration. For legacy saves, reapply the Civ
majority cap when city counts are available without starting an additional draft or awarding placement points
again.

## Verification
Compiled the production host finish, store opening and reconciliation paths with a synthetic roster, clock and
an in-memory encoded Rivals store. Five noncapital cities at a target of five gave a 20-second timer. Loading
the same ranking into a reset race with both players present gave 300 seconds. Reapplying the qualifying
progress and reporting again left 279 after 21 seconds. No actual city simulation or live save was run.

## History
- 2026-12-29: Opened during the campaign review of main at c4c41e0d.
