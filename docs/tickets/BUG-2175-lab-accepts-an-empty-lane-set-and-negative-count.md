---
id: BUG-2175
title: Lab accepts an empty lane set and negative counts can exceed the configured cap
status: open
kind: tooling
stage: Tools
reported: 2026-12-29
source: Isolated lane selection audit
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-2174, BUG-0259
---

## Report
With three parallel cases selected, `--lanes 0` or reserving every lane via `--skip` ends with `PASSED: 0/0`, a successful JSON verdict and exit 0. In the same selector, `--lanes -1` requests nine lanes when the configured maximum is six.

## Root cause
The `run` parser in `tools/lab.py` accepts any integer. `cmd_run()` only clamps counts greater than the cap before slicing eligible IDs with `[:a.lanes]`. A negative bound excludes items from the end of the list. An empty slice launches no workers. No check for an empty allocation precedes the final `all()` over the received rows. This path needs no worker exception.

## Fix
Open. Validate positive effective counts and caps, respect the explicit `--lane` override, and reject an empty filtered set before locking lanes or starting a build. Report the actual number of IDs used. Test positive caps, skipped lanes and nonpositive values in isolation.

## Verification
Isolated `lab_scheduler.py` probe on c4c41e0d. Use the actual CLI and scheduler with three synthetic cases, stub lane acquisition, game control, builds and resource checks, and block process creation. With `SPORE_MAX_LANES=6`, a request for eight used IDs 1 through 6. A request for -1 selected IDs 1 through 9. Both zero and a request for one with all ten reserved produced zero rows and `**all passed**`. No game, profile or hardware load was involved.

## History
- 2026-12-29: Opened during the isolated review of c4c41e0d.
