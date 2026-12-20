---
id: BUG-1919
title: Cell Rivals repeated reports can erase a pending diet and DNA restore
status: fixed
kind: bug
stage: Cell
reported: 2026-12-19
source: Native repeated progress reports following BUG-1910
role: host
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: b74fdb14
tests: tests/cell_rivals_tests.cpp
switch: rivals.cell_rejoin_progress
signature:
docs: docs/re/cell.md
related: BUG-1603, BUG-1910, BUG-1918
---

## Report
A rejoining guest repeated an unchanged progress report before applying the first guarded
restore. The host lost the pending diet and refund. If the guest was visiting the editor
during delivery there was no second attempt.

## Root cause
The host marked the connection as reported on the first restore attempt. The next equal
food report unconditionally saved the inherited diet and spend. Sending the first reply
was mistaken for successful application.

## Fix
Remember the reported food, plant count and spend for the pending comparison. Permit a
rate-limited retry during the restore window only while those three inputs remain identical.
A changed meal, edit or successful application cancels the retry. A new connection starts
with no pending comparison.

## Verification
- FAIL on `47644c2e` in `out/dec19b/cell/before.log`. The repeated packet changed 100 plant points
  to 35 and a refund of 40 DNA to a charge of 15.
- PASS in `out/dec19b/cell/reload.log`. A repeat within the throttle window kept
  the saved values. The next retry delivered them, and a later deliberate edit was accepted.
  The 121 native checks exercise production handlers with simulated engine calls and transport.
- PASS in `out/dec19b/cell/test-after.log` with 402 ASan/UBSan checks. Mixed builds passed
  20 cases each against `41a9c0d7` and `47644c2e` in `out/dec19b/cell/interop.log` and
  `out/dec19b/cell/interop_476.log`.

## History
- 2026-12-19: Reproduced offline, fixed and verified.
- 2026-12-19: released in 0.8.9.
