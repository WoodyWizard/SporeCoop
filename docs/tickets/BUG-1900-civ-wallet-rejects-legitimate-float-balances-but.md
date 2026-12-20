---
id: BUG-1900
title: Civ wallet rejects legitimate float balances but accepts repeated rounding credits
status: fixed
kind: bug
stage: Civ
reported: 2026-12-19
source: Regression audit of BUG-1724
role: host
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: ee998d69
tests: tests/civ_tests.cpp
switch: none (native regression compared with the pre-fix implementation)
signature:
docs:
related: BUG-1724, BUG-1899, BUG-1904
---

## Report
A guest at 70,000,000 receiving 5 read 70,000,008 from the game, which the host rejected. At smaller balances, repeated reports could add 1 each without any income.

## Root cause
The host calculated changes in double precision and accepted a fixed extra unit with each report. The engine stores a float after each write. At the wallet limit the stored value rounds to 100,000,000.

## Fix
Compare each report to the engine-representable balance after known changes and verified planner credits. Keep the public ledger value within the configured limit. Calculate purchase costs from the same stored float.

## Verification
- FAIL in `out/dec19/tribe/civ-before.log` for rounded reports, the configured ceiling and repeated one-unit increases.
- PASS in `out/dec19/tribe/civ-after.log` with ASan and UBSan. Two credits of 5 at 70,000,000 yield 70,000,016 and a verified refund can be spent only once.

## History
- 2026-12-19 Opened, reproduced and fixed.
- 2026-12-19: released in 0.8.9.
