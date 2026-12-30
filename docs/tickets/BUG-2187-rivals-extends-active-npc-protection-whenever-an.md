---
id: BUG-2187
title: Rivals extends active NPC protection whenever another player joins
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
related: BUG-1817, BUG-2056
---

## Report
An online player's paid NPC protection can last longer than the advertised 600 seconds when a third player
joins. The amount added depends on the age of the last Rivals snapshot and can accumulate on repeated joins.

## Root cause
mods/coop/rivals.cpp:1662-1674 restores persisted state for everyone on each join. For an existing live
protection at 454-467 it takes the later of its deadline and now plus the old remaining duration. Online
protections tick live only (rivals_logic.h:1820-1833). The persistence snapshot refreshes on broadcast
(rivals.cpp:273-282,574), normally up to five seconds apart at 1559-1562. Restoring it mid-interval silently
adds elapsed time back.

## Fix
Open. Restore missing protections for the returning owner only or leave matching live deadlines authoritative
during roster changes. Keep the offline-owner countdown and deliberate renewal path. Test a join between
broadcasts with one protected player continuously online.

## Verification
Compiled the registered join handler, snapshot sync, persistence restore and Influence helpers with a mock
roster, clock and inert transport. Paid for protection at t=100. At t=104 the live timer showed 596 seconds and
the snapshot 600. Joining player 2 moved the deadline from 700 to 704. At 701 the control was unprotected and
the join case still protected. Both expired at 704. No game or live network session.

## History
- 2026-12-29: Opened during the campaign review of main at c4c41e0d.
