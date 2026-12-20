---
id: BUG-1956
title: Ignored Cell hits can block revival or credit a kill on an already defeated avatar
status: fixed
kind: bug
stage: Cell
reported: 2026-12-19
source: Gameplay audit following BUG-1685 and BUG-1705
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 96a01f17
tests: tests/cell_tests.cpp, tests/cell_rivals_tests.cpp
switch: none (native handler comparison against 8154ac1d)
signature:
docs:
related: BUG-1511, BUG-1685, BUG-1705, BUG-1955
---

## Report
A friendly hit or poison contact on an invulnerable player can make the only helper ineligible to revive that player for 15 seconds. A second hit on a depleted avatar can also count another kill if the game's death flags have not caught up with HP.

## Root cause
The Together handlers registered a recent attacker before checking whether the avatar could take damage. The Rivals path credited a lethal hit before checking for zero HP or the break animation. In the native probe, two consecutive lethal hits before the dying flag was set produced two kill reports.

## Fix
Use one eligibility check in Together and Rivals for positive HP, invulnerability, dead and dying flags and the three break or swallow states. Check poison contact before recording the attacker. For a valid direct hit, record the attacker after eligibility checks and before the knockout chooses a helper.

## Verification
- FAIL at 8154ac1d in `out/dec19c/early/cell_before.log`. Simulated invulnerable victims retained the attacker despite taking no damage. A zero-HP victim and an avatar in state 8 both yielded another rival kill. Delaying the dying flag across two lethal hits produced two death calls.
- PASS in `out/dec19c/early/cell_after.log` under ASan and UBSan. Ignored hits preserve helper eligibility. The two-hit probe produced one kill and one death. The valid lethal Together hit retained its attacker. Portable tests passed in `out/dec19c/early/cell_tests.log` and `out/dec19c/early/cell_rivals_tests.log`. The timing window was simulated, not observed in a live match.

## History
- 2026-12-19 Reproduced with simulated avatars, corrected in 96a01f17 and covered by native regressions.
- 2026-12-19: released in 0.8.9.
