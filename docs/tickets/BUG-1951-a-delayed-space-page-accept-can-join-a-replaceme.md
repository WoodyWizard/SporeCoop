---
id: BUG-1951
title: A delayed Space page Accept can join a replacement contract
status: fixed
kind: bug
stage: Space
reported: 2026-12-19
source: Deferred Space page button audit after BUG-1814, BUG-1881 and BUG-1920
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: c9cec06c, 51bc3001
tests: space_buttons
switch: space.contract_button
signature:
docs:
related: BUG-1582, BUG-1814, BUG-1954
---

## Report
F9 showed a survey of one star. The host cancelled it and offered another survey
of two stars before the pending Accept action ran. That action joined the new crew.

## Root cause
Space actions are deferred outside the frame. The contract row called accept_mine()
without remembering which offer it described. The same queue also kept Jump there
actions alive after a contract ended.

## Fix
Capture the contract ID and world epoch when building its buttons. Reject a stale
action before accepting, travelling or landing. Preserve the existing acceptance
rules for offers that are still current.

## Verification
- FAIL in out/lab/20261219-134721. Replaying the old action added the host to the new crew.
- PASS in out/lab/20261219-135243. The new crew remained empty until a fresh Accept click.
- Native ASan/UBSan replay of the contract rows in out/dec19c/space/before.log
  and after.log also confirmed the cancelled jump was rejected.

## History
- 2026-12-19: reproduced, fixed and verified on fix/stability-dec19.
- 2026-12-19: released in 0.8.9.
