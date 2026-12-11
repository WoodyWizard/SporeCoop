---
id: BUG-1803
title: Civ: Editor -> Civ return leaks 0x4BF38A7 modal pause and leaves permanent black screen when CivGame_EditorReturn does not reopen planner
status: open
kind: freeze
stage: Civ
reported: 2026-12-11
source: Overnight v0.8.8 DeepSeek playtest marathon (07-civ-together PLAYTEST-012)
role: both
versions: 0.8.8
fixed_in:
branch:
commits:
tests:
signature:
docs:
related:
---

## Report
<!-- what the player (or the test) saw, in our words; no player names, no paths from their PC -->

## Root cause
<!-- observed (runtime, logs, disassembly) vs inferred -->

## Fix
<!-- what changed and why; the switch to turn it off for tests (coop.fix <name>) -->

## Verification
<!-- the test: FAIL without the fix, PASS with it, each with its lab run id (out/lab/YYYYMMDD-HHMMSS);
     or a line `no-fail-run: <reason>` (docs only, regression only, not reproducible) -->

## History
- 2026-12-11: opened.
