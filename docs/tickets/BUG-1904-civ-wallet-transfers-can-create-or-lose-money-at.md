---
id: BUG-1904
title: Civ wallet transfers can create or lose money at the float and balance limits
status: fixed
kind: bug
stage: Civ
reported: 2026-12-19
source: Regression audit of BUG-1468, BUG-1899 and BUG-1900
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 70be3049
tests: tests/civ_tests.cpp
switch: none (native regression compared with the pre-fix implementation)
signature:
docs:
related: BUG-1468, BUG-1899, BUG-1900
---

## Report
A transfer of 500 from a host holding 70,000,000 cost 496 while the recipient gained 500. A full recipient or a payer short by less than half a unit could also lose or create money.

## Root cause
The transfer accepted a half-unit overdraft and committed both writes without checking the recipient limit or how the engine would round the debit and credit.

## Fix
Require full funds and check both float writes before changing either wallet. Reject a transfer at the limit or when rounding changes a side or the difference between sides by at least half a Sporebuck.

## Verification
- FAIL in `out/dec19/tribe/transfer-before.log` for six of eight cases. A native harness ran the actual host transfer function from 41a9c0d7 with a float-backed host, a guest ledger and stubbed game services.
- PASS for all eight in `out/dec19/tribe/transfer-after.log`. The portable checks in `tests/civ_tests.cpp` also pass with ASan and UBSan in `out/dec19/tribe/civ-after.log`.

## History
- 2026-12-19 Opened, reproduced and fixed.
- 2026-12-19: released in 0.8.9.
