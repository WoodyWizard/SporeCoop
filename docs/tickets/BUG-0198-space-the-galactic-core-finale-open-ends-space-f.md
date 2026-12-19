---
id: BUG-0198
title: Space: the galactic core finale, open ends (space_finale.cpp)
status: open
kind: feature
stage: Space
reported: 2026-10-27
source: docs/known-issues.md (ticket backfilled 2026-10-27)
role: both
versions: 0.7.2.4 (main) and earlier
fixed_in:
branch:
commits:
tests: space_finale, space_finale_alone, space_finale_gone, space_finale_fly
signature:
docs:
related: BUG-0820, BUG-1045, BUG-1415, BUG-1815, BUG-1966, BUG-1967
---

## Report
* The Core tests jump near the gate. A continuous trip through Grox territory with combat
  remains unverified. A guest joining a save after the host's entry can inherit the one-time
  cinematic flag.
* In Together, a player waiting for another ship can choose Enter now. There is no timeout.
  From system view the flight may require zooming out and choosing Fly to a second time.

## Root cause
The save carries the core entry flag. The gate is not a normal planetary system. A flight
from system view uses the last nearby system, then the galaxy view for the final step.

## Fix
BUG-0820 excludes partners who already entered. BUG-1045 protects disabled ships.
BUG-1415 protects rewards across restores. BUG-1967 cancels pending Together flights on
a switch to Rivals. The original GOG 2016-only coverage note is obsolete.

## Verification
- GOG 2024, out/lab/20261219-144213. Both finale scenarios reached their gameplay checks,
  including joint entry or Enter now and the Staff of Life. The runs failed the shared-drive
  setup assertion tracked in BUG-1966.
- FAIL in out/lab/20261219-144430, space_finale_fly. A queued flight survived a mode change
  before the BUG-1967 fix.
- PASS in out/lab/20261219-145540. space_finale_fly cancelled a queued teleport after
  the switch to Rivals and checked ordinary flights with full and empty energy.
- PASS in out/lab/20261219-145617, GOG 2024. The two Fly to steps reached the gate.
  Both tests retained 42 charges across rejoin. In space_finale_alone the guest changed
  from entered=0 before rejoin to entered=1 after loading the host's world.

## History
- 2026-10-27: first recorded in docs/known-issues.md.
- 2026-10-27: ticket backfilled from docs/known-issues.md (every entry carries its ticket id, CLAUDE.md 1).
- 2026-12-19: reviewed current game code and regression coverage. Narrowed the remaining scope.
