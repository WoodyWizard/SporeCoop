---
id: BUG-1907
title: Cell Rivals restores rejected meals and can award a false finish
status: fixed
kind: bug
stage: Cell
reported: 2026-12-19
source: Native replay of crossed progress and rollback packets from BUG-1603 and BUG-1705
role: host
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 6719bcb9
tests: tests/cell_rivals_tests.cpp
switch: cell.rivals_food_ack
signature:
docs: docs/re/cell.md
related: BUG-1431, BUG-1603, BUG-1705
---

## Report
The host rejected a contested plant worth six points. Before receiving the correction,
the guest reported 1000 instead of 994 food. The host awarded a race finish and remembered
1000 for rejoin. The same ordering raised a regular meal from 220 to 226 and plant food from
100 to 106 even after the guest rolled it back.

## Root cause
The guest sends the meal action before its progress on the reliable channel. The host deducted
the disputed amount from the stored floor and accepted the next speculative report immediately.
That report could trigger stage completion and raise the persistent floor. The next corrected
report then triggered a restore inside the 45-second rejoin window.

## Fix
Append an optional serial to the Cell food rollback. Echo it in the next Cell progress report
only from the step that applies the correction. Keep the last accepted progress until the latest
receipt arrives. A ten-second timeout releases the wait if a stage change discards that step.
Old clients omit the receipt and use the previous behavior. Both peers must be updated to suppress
crossing reports. The faction envelope and family revision stay unchanged.

## Verification
- FAIL on `1d8ec057` in `out/dec19/cell/crossing-before.log` and with `cell.rivals_food_ack` off
  in `out/dec19/cell/crossing-off.log`. The host called stage completion for a rejected bite.
- PASS in `out/dec19/cell/crossing-after.log`. Both 220 and 994 stayed intact through the crossed
  report, correction and disconnect. Neither triggered a finish. Legacy readers and writers
  still applied the six-point correction in all 20 cases in `out/dec19/cell/interop.log`.
- PASS in the native Cell Rivals suite (374 checks under ASan/UBSan, `out/dec19/cell/test-ack.log`).
  The packet replays use the production handlers with simulated game and transport calls.

## History
- 2026-12-19: Reproduced offline, fixed and covered by regression tests.
- 2026-12-19: released in 0.8.9.
