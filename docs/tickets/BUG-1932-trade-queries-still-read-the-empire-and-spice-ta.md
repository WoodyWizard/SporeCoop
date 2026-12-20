---
id: BUG-1932
title: Trade queries still read the empire and spice tables while Space is suspended
status: fixed
kind: bug
stage: Space
reported: 2026-12-19
source: Extending the Space away query checks from BUG-1905
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 53e714e9
tests: space_reward_away
switch: none (native lifetime guards)
signature:
docs:
related: BUG-1905
---

## Report
Trade queries still reached native Space data while the editor or adventure temporarily owned the game.

## Root cause
The money and spice accessors trusted the presence of game objects during suspension. Deal lookup could still reach the location helper.

## Fix
Require an active Space world for native empire and spice lookups and stop the affected commands before the deal and price queries.

## Verification
- FAIL in out/lab/20261219-130545. With coop.space away 1 the money command still returned 100000, the spice table contained live prices and the deal command proceeded to lookup.
- PASS in out/lab/20261219-130834. All three queries respected suspension and native access resumed afterwards. The test simulates absence. No crash was reproduced.

## History
- 2026-12-19: opened, corrected in 53e714e9 and verified.
- 2026-12-19: released in 0.8.9.
