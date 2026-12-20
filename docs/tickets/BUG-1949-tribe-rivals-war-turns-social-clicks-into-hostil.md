---
id: BUG-1949
title: Tribe Rivals War turns Social clicks into hostile orders
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-19
source: Gameplay button audit following BUG-1776 and BUG-1887
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: f9fba303
tests: rivals_tribe_polish, ff_tribe
switch: rivals.tribe_war_stance
signature:
docs:
related: BUG-1776, BUG-1887, BUG-1948
---

## Report
In Tribe Rivals at War, select a citizen and press Social on the native HUD.
The cursor over another player's citizen offers Attack, as if Attack were still selected.

## Root cause
The War override supplied Attack, Raid or RaidFood whenever the player had a living
selection. It ignored the active stance even if the game supplied a social action.

## Fix
Only add combat cursors in Attack mode. Honor the game's non-hostile choices and suppress
hostile actions in Social mode. The lab clicks the actual stance buttons, waits for the
entry pause to end and reads the game's stance before checking the action on the same rival.

## Verification
- FAIL in out/lab/20261219-134500. The guest selected Social, yet ChooseInputActionID returned 10 on a living rival.
- In out/lab/20261219-134721, the paused game missed the stance click. The test now waits for game time before clicking.
- PASS in out/lab/20261219-135034. Social returned 0 on the rival and blocked the synthetic RaidFood cursor. Attack restored actions 10 and 33. The Neutral and empty-selection checks still passed, as did ff_tribe. Zero faults.

## History
- 2026-12-19: reproduced, fixed in f9fba303 and verified in the lab.
- 2026-12-19: released in 0.8.9.
