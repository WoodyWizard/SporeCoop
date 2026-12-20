---
id: BUG-1942
title: Switching social targets can leave the old NPC frozen after a refused click
status: fixed
kind: bug
stage: Creature
reported: 2026-12-19
source: Gameplay audit following BUG-1842 and BUG-1859
role: guest
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 2c9519cf, 11a5e0f8
tests: tests/social_tests.cpp
switch: none (native handler comparison against 8154ac1d)
signature:
docs:
related: BUG-1842, BUG-1859, BUG-1941
---

## Report
A guest switches directly from NPC A to NPC B during a social game. If B is no longer available, A can stay occupied on the host until the old game times out. A prompt that crosses the switch can also make the old mirror perform a move and overwrite the guest's current prompt.

## Root cause
The input handler replaced the engaged ID before the next tick could cancel the previous target. Several host rejection paths return before clearing the old game. The guest checked the target only after saving the prompt and playing its animation.

## Fix
Send the existing cancel message for the previous NPC before engaging a different one. The host preserves wins that are already settling. Ignore prompts for other NPCs and out-of-range rounds before changing guest state or playing a reaction.

## Verification
- FAIL at 8154ac1d in `out/dec19c/early/before.log`. In a native probe of the engagement, cancellation, refusal and prompt handlers, switching from 7 to unavailable 9 kept the host game for 7. A late prompt for 7 still played and replaced the current prompt.
- PASS in `out/dec19c/early/after.log` under ASan and UBSan. The unfinished game for 7 was released, another player's game and a pending win remained intact, and the old prompt triggered no reaction or target change. Portable tests passed in `out/dec19c/early/social_tests.log`.

## History
- 2026-12-19 Reproduced on a native harness with simulated game objects, corrected in 2c9519cf and covered by the native unit suite.
- 2026-12-19: released in 0.8.9.
