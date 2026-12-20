---
id: BUG-1959
title: Space rescue still shows a disabled partner after switching to Rivals
status: fixed
kind: bug
stage: Space
reported: 2026-12-19
source: Space page action audit after BUG-1786 and BUG-1815
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 5e392884
tests: space_buttons
switch: space.rescue_button
signature:
docs:
related: BUG-0131, BUG-1786, BUG-1815
---

## Report
After the host changed from Together to Rivals, a rescue row still disclosed a
disabled ship's status and location. A pending rescue jump could also fire after
the ship had recovered.

## Root cause
The receiver checked rescue eligibility when the disable event arrived. The page
kept using the stored event until the timer expired or the ship recovered. A queued
jump remembered only the player number.

## Fix
Hide rescue rows outside Together and suppress follow-up notices to former
teammates. Require the same active disable event and current rescue eligibility
before running a queued jump.

## Verification
- FAIL in out/lab/20261219-135240. With space.rescue_button off the rescue row survived
  the mode switch.
- PASS in out/lab/20261219-135243. Together showed the disabled partner. Rivals hid the row
  while the ship was still disabled.
- ASan/UBSan replay of the rescue row in out/dec19c/space/squad_before.log
  and squad_after.log also checked delayed jumps after a repair or a mode switch.

## History
- 2026-12-19: reproduced, fixed and verified on fix/stability-dec19.
- 2026-12-19: released in 0.8.9.
