---
id: BUG-1912
title: Cell editor can discard a denied meal and turn 994 food into a race finish
status: fixed
kind: bug
stage: Cell
reported: 2026-12-19
source: Delayed step replay of BUG-1907 across an editor visit
role: guest
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 25fce8c7
tests: tests/cell_rivals_tests.cpp, rivals_cell, cell_coop
switch: cell.rivals_food_ack
signature:
docs:
related: BUG-0633, BUG-1433, BUG-1907
---

## Report
A rival at 994 food ate a disputed plant worth six and entered the editor. On return
the guest still had 1,000 and the host awarded a finish and saved 106 plant points
instead of 100. This happened both when the correction arrived in the editor and when
the editor opened between receipt and the next simulation step.

## Root cause
The original handler required an active Cell stage, and the normal deferred food queue
is cleared on leaving that stage. The editor leaves the same world open. A visit longer
than the host's receipt timeout allowed the next speculative report to finish the race.

## Fix
Keep the meal values in the Rivals world until a Cell step can apply them. Retry after
a cancelled callback and withhold the next progress report until the corrections drain.
Apply each diet adjustment in order and echo the last applied receipt. Clear the values
on a real world or session change. Preserve the normal food queue's cleanup for all other uses.

## Verification
- FAIL in out/dec19/cell/editor-before.log. The simulated visit lasted 15 seconds. Both
  timings produced a false finish at 1,000 and persisted the extra food on disconnect.
- PASS in out/dec19/cell/editor-after.log. All 67 native handler checks passed with
  simulated engine calls, including both timings at 994 and no repeated deductions.
  The portable tests passed 385 checks under ASan and UBSan (out/dec19/cell/editor-unit.log).
  The 20 mixed-build cases also passed in out/dec19/cell/editor-interop.log.
- PASS for rivals_cell and cell_coop in out/lab/20261219-124845. These runs check
  ordinary play and stage completion. The editor timing was tested in the replay.

## History
- 2026-12-19: opened, corrected in 25fce8c7 and verified.
- 2026-12-19: released in 0.8.9.
