---
id: BUG-0191
title: Space contracts: what is not done (space_contracts.cpp, 2026-10-23)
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
tests: space_contracts, space_buttons, party_space_survey, space_reward_away
signature:
docs:
related: BUG-1486, BUG-1647, BUG-1814, BUG-1828, BUG-1951, BUG-1954
---

## Report
* Armada requires a host-owned colony. The jump selects a star, so a guest may still have to
  fly to the correct planet. A defended colony can beat a wave with its turrets. A native badge
  dialog must be dismissed before using F9.
* A running contract fails if a departure leaves fewer than the required ships. There is no rejoin
  grace period. Only an open offer accepts players. Check leaving during a delegated wave and
  rejoining before a new offer.
* The available contracts are Armada and Survey. Joint terraforming was never implemented.

## Root cause
Armada uses the game's colony raid. Target selection checks both ownership and mirror state.
The host prunes the crew against the session roster and reports R_LEFT below the required count.

## Fix
BUG-1647 lets two guests fight a wave without the host on the planet. BUG-1954 stops Land
from selecting an unrelated active planet. BUG-1814 locks the crew at activation. BUG-1828
checks each recipient's rank and inventory and can choose a different tool for the guest.

## Verification
- PASS in out/lab/20261219-135243. space_contracts exercised Armada, Survey and timeout.
  space_buttons rejected the wrong planet and a replaced offer.
- The two-game runs do not cover a guest-led wave interrupted by a disconnect.

## History
- 2026-10-23: first recorded in docs/known-issues.md.
- 2026-10-27: ticket backfilled from docs/known-issues.md (every entry carries its ticket id, CLAUDE.md 1).
- 2026-12-19: reviewed current game code and regression coverage. Narrowed the remaining scope.
