---
id: BUG-2176
title: Automatic lab lane selection can include the owner-reserved lane with valid options
status: open
kind: tooling
stage: Tools
reported: 2026-12-29
source: Local systems review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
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
Open. Exclude owner-reserved lanes when assigning ordinary workers automatically, using a single reservation
policy shared with the auxiliary selector. Keep deliberate owner selection distinct. Report insufficient
capacity explicitly. This is independent of the empty or negative counts in BUG-2175.

## Verification
Extracted just the selector statements from cmd_run into a Python fixture with a synthetic environment and a
stubbed lane availability function. No locks, workers, real lane queries or games. With three requested lanes
and 1 through 4 skipped the main list was [5, 6, 7] and the auxiliary selector correctly skipped 8 and chose 9.
Skipping 1 through 5 produced [6, 7, 8]. Adding 8 to that skip set produced [6, 7, 9].

## History
- 2026-12-29: Opened during the systems review of main at c4c41e0d.
