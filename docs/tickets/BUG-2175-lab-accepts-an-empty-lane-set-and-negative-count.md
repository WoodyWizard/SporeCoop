---
id: BUG-2175
title: Lab accepts an empty lane set and negative counts can exceed the configured cap
status: fixed
kind: tooling
stage: Tools
reported: 2026-12-29
source: Isolated lane selection audit
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/coop-815-integration
commits: f34023af
tests: tools/tests/lab_selftest.py
signature:
docs:
related: BUG-2174, BUG-0259
---

## Report
With three parallel cases selected, `--lanes 0` or reserving every lane via `--skip` ends with `PASSED: 0/0`, a successful JSON verdict and exit 0. In the same selector, `--lanes -1` requests nine lanes when the configured maximum is six.

## Root cause
The `run` parser in `tools/lab.py` accepts any integer. `cmd_run()` only clamps counts greater than the cap before slicing eligible IDs with `[:a.lanes]`. A negative bound excludes items from the end of the list. An empty slice launches no workers. No check for an empty allocation precedes the final `all()` over the received rows. This path needs no worker exception.

## Fix
Added `select_lanes()` in `tools/lab.py` and invoked it in `cmd_run()` before creating a run directory, taking lane locks, or starting a build. It rejects nonpositive `SPORE_MAX_LANES`, nonpositive `--lanes` (unless overridden by explicit `--lane`), nonpositive `--repeat`, and empty filtered lane pools, deduplicates explicit `--lane` IDs, and sets `a.lanes = len(a.lane_ids)` so printed and JSON counts match the actual lane list.

## Verification
- Pre-fix FAIL (`c9e49a0e`, `tools/tests/lab_selftest.py --case lane_validation_case`): `--lanes 0`, `all skipped`, and `SPORE_MAX_LANES=0` exited 0 with `ids=[]`; `--lanes -1` selected 9 lanes `[1..9]`; `SPORE_MAX_LANES=-2` selected 8 lanes `[1..8]`. Adjacent controls (`--lanes 8` capped to 6 and explicit `--lane 4,2,4`) passed.
- Post-fix PASS (`f34023af`, `make unit-lab unit-verdict`): `lane_validation_case` rejects all 5 invalid configurations with zero locks, zero builds, and zero run directories created, while explicit deduplicated `--lane` overrides and positive cap controls pass with exact reported lane counts.

## History
- 2026-12-29: Opened during the isolated review of c4c41e0d.
- 2026-12-30: Fixed in f34023af on fix/coop-815-integration; verified with `make unit-lab unit-verdict`.
- 2026-12-30: released in 0.8.16.
