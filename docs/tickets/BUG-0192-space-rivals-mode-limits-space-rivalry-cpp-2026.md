---
id: BUG-0192
title: Space rivals mode: limits (space_rivalry.cpp, 2026-10-23)
status: open
kind: feature
stage: Space
reported: 2026-10-23
source: docs/known-issues.md (ticket backfilled 2026-10-27)
role: both
versions: 0.7.2.4 (main) and earlier
fixed_in:
branch:
commits:
tests: space_rivalry, space_kept_key, space_trade_war, space_finale_fly, space_merge_away
signature:
docs:
related: BUG-1029, BUG-1107, BUG-1550, BUG-1769, BUG-1786, BUG-1943, BUG-1967, BUG-1981
---

## Report
* War damage sent by the firing game is the amount received by the damage hook. A controlled
  comparison of boosted and unboosted shots against a player ship is still missing.

## Root cause
The rivalry relay consumes a shot against a war puppet before native damage processing on
that copy. The merge uses reported or kept budgets while the guest cannot report a new one.

## Fix
Newcomers to an existing Rivals game start at zero and returning players recover their own
budget (BUG-1029, BUG-1107). BUG-1769 relays war hits by a player's defenders and turrets.
Trade, direct gifts, jumps and raid alerts now check relations (BUG-1786, BUG-1943). The Core
flight race on mode change has its own ticket, BUG-1967. BUG-1414 defers the shared
totals while a guest is away. BUG-1981 covers another split during that absence.

## Verification
- PASS in out/lab/20261219-134721. space_trade_war rejected a late gift and a stale trade after war.
- PASS in out/lab/20261219-144213. space_rivalry observed 47 laser hits, lethal damage, native respawn
  and the same war after rejoin. No boost comparison was made.

## History
- 2026-10-23: first recorded in docs/known-issues.md.
- 2026-10-27: ticket backfilled from docs/known-issues.md (every entry carries its ticket id, CLAUDE.md 1).
- 2026-12-19: reviewed current game code and regression coverage. Narrowed the remaining scope.
