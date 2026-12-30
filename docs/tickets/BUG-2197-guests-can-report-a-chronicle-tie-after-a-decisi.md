---
id: BUG-2197
title: Guests can report a Chronicle tie after a decisive stage win leaves the 32-row history
status: open
kind: desync
stage: All
reported: 2026-12-29
source: Local campaign review, review/main-c4c41e0d
role: guest
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1817, BUG-2097
---

## Report
At equal Chronicle totals the host can show a winner and guests a tie after the deciding stage victory falls out
of the most recent 32 scoring entries. A guest continuing the campaign can lose that tie-break as well.

## Root cause
mods/coop/rivals_logic.h:1527-1572 ranks equal scores by core completion and stage wins using explicit counters
with recent-history fallback. mods/coop/wire/rivals.h:233-244,316-320,402-414,543-563 transmits totals and a
bounded history without either explicit tie-break field. The guest applies this at rivals.cpp:1592-1597 and F9
derives stars or tie labels at 2848-2863. The guest handoff at 2339-2344 can save only the counters it has.

## Fix
Open. Include authoritative tie-break fields in compatible snapshot data, applying explicit zeros on each
update. Test eviction, slot reuse, guest Continue and older peers. Derive both the scoreboard and handoff from
the same decision inputs.

## Verification
A native fixture serialized and decoded real Rivals snapshots. At 100 points each with one earlier stage win for
P0 and second place plus a war win for P1, both sides selected P0. Adding 16 colony scores per player produced
260 each with 32 recent rows. The host still selected P0, the guest returned 255 (tie), and the decoded guest
handoff omitted the win. No UI rendering, game or actual slot write.

## History
- 2026-12-29: Opened during the campaign review of main at c4c41e0d.
