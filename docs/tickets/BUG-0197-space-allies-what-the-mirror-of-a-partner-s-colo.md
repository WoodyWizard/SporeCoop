---
id: BUG-0197
title: Space allies: what the mirror of a partner's colonies does not do (space_allies.cpp)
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
tests: space_allies, space_allies_own, space_session, rivals_space, tests/space_tests.cpp
signature:
docs:
related: BUG-0543, BUG-1036, BUG-1151, BUG-1550, BUG-1638, BUG-1645, BUG-1648, BUG-1675, BUG-1976, BUG-1977
---

## Report
* A regular mirror cannot replace an unrelated local NPC empire's colony. The colony restore
  path and synchronized ownership transfers have separate rules. A mirror can temporarily
  use local designs until the partner's species and creations arrive.
* The temporary empire's cleared relationship entry and the next political ID can survive
  a save. Offline colonies can stay visible as away while their owner is absent.
* Verify a plunder raid, the host defending a guest colony and three-player departures. A
  locally mirrored raid can still use the game's own-colony wording.

## Root cause
The partner roster describes colonies separately from each galaxy's native empire records.
The game keeps political IDs and relation entries. Shared defense runs a local raid where
the helper has landed and reports its outcome to the owner.

## Fix
BUG-0543 covers an additional planet in a shared star. The mirror now applies partner designs
and available city data. BUG-1151 covers saved cities and NPC-star restoration. BUG-1638 and
BUG-1648 cover stored colonies. BUG-1550 exercised a mirror at war. BUG-1977 checks which
raid a delayed local completion belongs to.

## Verification
- PASS in out/lab/20261104-113000. space_allies_own exercised the shared-star case.
- PASS in out/lab/20261125-041524. rivals_space observed a war relation on the mirror.
- FAIL in out/lab/20261219-144213. space_allies reached the correct system and colony,
  then requested landing too early (BUG-1976). The subsequent raid assertions depend on landing.

## History
- 2026-10-27: first recorded in docs/known-issues.md.
- 2026-10-27: ticket backfilled from docs/known-issues.md (every entry carries its ticket id, CLAUDE.md 1).
- 2026-11-04 (fix/w42-space-play): the case players meet most (a partner's new colony in a star system both
  own since the join, "your own star system") fixed as BUG-0543 (allies.own_star, test space_allies_own): a
  record-level colony of my empire, undone before saves. Still open from this list: a colony in an NPC empire's
  system in my copy; the mirror's species is mine; a mirror (or own-system) colony has the game's one city, not the
  partner's cities, buildings or stored spice; raids on an own-system copy are not mirrored (untested); the frozen
  ally after a leave; rivals mode with the mirror as an enemy (not re-checked).
- 2026-12-19: reviewed current game code and regression coverage. Narrowed the remaining scope.
