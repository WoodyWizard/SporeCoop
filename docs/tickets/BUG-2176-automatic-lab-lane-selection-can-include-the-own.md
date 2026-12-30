---
id: BUG-2176
title: Automatic lab lane selection can include the owner-reserved lane with valid options
status: fixed
kind: tooling
stage: Tools
reported: 2026-12-29
source: Local systems review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/coop-815-integration
commits: f34023af
tests: tools/tests/lab_selftest.py
signature:
docs:
related: BUG-0468, BUG-2175
---

## Report
An automatic run with a valid positive count of three lanes and the first five marked busy selects lanes 6, 7
and 8, including the lane reserved for the owner in AGENTS.md:17. No explicit lane selection, unusual cap or
invalid number is necessary.

## Root cause
tools/lab.py:1048-1062 constructs the main worker list by filtering only the provided skip set. The separate
auxiliary lane selector at 1065-1074 excludes lane 8 under BUG-0468. Main lane locks prevent overlap with
another locked run, but do not encode a permanent reservation. The worker list goes to setup and the initial
cleanup loop at 1078-1087.

## Fix
Introduced shared reservation constants `OWNER_RESERVED_LANES = frozenset({8})` and
`FREE_LANE_RESERVED = OWNER_RESERVED_LANES | frozenset({1})` in `tools/lab.py` used by both `select_lanes()`
(automatic worker assignment) and `select_free_lane()` (auxiliary `SPORE_FREE_LANE` assignment). Explicit
`--lane 8` now requires `--allow-reserved`, keeping deliberate owner overrides distinct. Insufficient capacity
is reported explicitly and an empty eligible pool exits before taking locks or building.

## Verification
- Pre-fix FAIL (`c9e49a0e`, `tools/tests/lab_selftest.py --case reserved_lane_case`): with `--skip 1,2,3,4,5 --lanes 3`
  auto-selection chose `[6, 7, 8]`; with `--skip 1..7` chose `[8, 9, 10]`; with only lane 8 free returned `rc=0`;
  explicit `--lane 8` succeeded without `--allow-reserved`. Adjacent control (`--skip 1..4`) passed (`[5, 6, 7]`, spare `9`).
- Post-fix PASS (`f34023af`, `make unit-lab unit-verdict`): `reserved_lane_case` passes all 6 checks (`--skip 1..5` selects
  `[6, 7, 9]` and spare `10`, `--skip 1..7` selects `[9, 10]` and reports 2 lanes, only lane 8 free refuses before
  locks/build, `--lane 8` requires `--allow-reserved`).

## History
- 2026-12-29: Opened during the systems review of main at c4c41e0d.
- 2026-12-30: Fixed in f34023af on fix/coop-815-integration; verified with `make unit-lab unit-verdict`.
- 2026-12-30: released in 0.8.16.
