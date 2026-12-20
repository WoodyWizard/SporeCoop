---
id: BUG-1899
title: Civ pending wallet operations disagree with partial acknowledgements at balance limits
status: fixed
kind: desync
stage: Civ
reported: 2026-12-19
source: Regression audit of BUG-1468 and BUG-1724
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: ee998d69
tests: tests/civ_tests.cpp
switch: none (native regression compared with the pre-fix implementation)
signature:
docs:
related: BUG-1468, BUG-1724, BUG-1900
---

## Report
A wallet starting at 2, charged 10 and credited 20, showed 12 on the host until the first acknowledgement arrived. The engine had already clamped the charge at zero, so the resulting balance was 20.

## Root cause
The ledger summed pending deltas before clamping. The game clamps every write to the civilization wealth field at +0x98. The guest also combined deltas while its civilization was absent and could process a newer change before older deferred changes.

## Fix
Replay pending changes in order with the same precision and limits as the engine. Use the same prediction for partial reports and the host balance. Flush deferred guest changes before the next change or report.

## Verification
- FAIL in `out/dec19/tribe/civ-before.log` for both lower and upper balance limits.
- PASS in `out/dec19/tribe/civ-after.log` with ASan and UBSan. Partial acknowledgements preserve the predicted balance, and the deferred replay matches immediate writes.

## History
- 2026-12-19 Opened, reproduced and fixed.
- 2026-12-19: released in 0.8.9.
