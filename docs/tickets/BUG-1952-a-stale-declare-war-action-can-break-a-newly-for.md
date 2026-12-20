---
id: BUG-1952
title: A stale Declare war action can break a newly formed alliance
status: fixed
kind: bug
stage: Space
reported: 2026-12-19
source: Deferred Space page button audit after BUG-1814, BUG-1881 and BUG-1920
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: c9cec06c, 0e4d023a
tests: space_buttons
switch: space.relation_button
signature:
docs:
related: BUG-1550, BUG-1944
---

## Report
A Declare war click made while neutral could still break an alliance concluded
before the queued action executed.

## Root cause
The row retained an action code and a player number. The request handler used
the current relation to interpret it. In particular, Declare war and Break alliance
use the same action code. The two kinds of Accept also share an action code.

## Fix
Bind diplomacy actions to the displayed relationship, mode, world and player.
Discard a click if any of these changes before the request is sent.

## Verification
- FAIL in out/lab/20261219-134721. A delayed neutral action ended an alliance.
- PASS in out/lab/20261219-135243. The host and guest still reported the alliance after replay.

## History
- 2026-12-19: reproduced, fixed and verified on fix/stability-dec19.
- 2026-12-19: released in 0.8.9.
