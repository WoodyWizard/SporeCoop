---
id: BUG-1963
title: A second approved superweapon can overwrite a shot waiting for the pause to end
status: fixed
kind: bug
stage: Civ
reported: 2026-12-19
source: Pending action audit following BUG-0117, BUG-0404 and BUG-1961
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 15fa84c1, 0e38be4a, 99d289bf
tests: civ_sw_replace, civ_sw_vote
switch: core.vote_queue
signature:
docs:
related: BUG-0117, BUG-0404, BUG-1961
---

## Report
A guest asks for type 3. The host approves while paused. The guest asks for type 9 before resume and the host can approve again. Only the later shot survives.

## Root cause
Closing an approved vote clears its active flag before the game can perform the action. The busy gate holds one action. A second accepted request can replace that action while the game is paused.

## Fix
Refuse another weapon request while the approved action is waiting. Preserve the previous selection and report the refusal through the existing vote-busy messages.

## Verification
- FAIL in out/lab/20261219-135835 with core.vote_queue off. The game accepted both requests, charged for one shot and fired type 9 instead of type 3.
- The earlier run out/lab/20261219-135717 reached the menu before the second request, tracked separately as BUG-1964. The test now leaves the old world before rejoining and waits for the new one to run.
- PASS in out/lab/20261219-140048. The second request reached the host and was refused. Type 3 fired after resume, the guest paid 2000 once and the host kept 10000. No faults in either game.

## History
- 2026-12-19: reproduced, fixed and verified.
- 2026-12-19: released in 0.8.9.
