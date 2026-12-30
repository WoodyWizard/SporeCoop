---
id: BUG-2218
title: The session lifecycle log gate loses residual owners after the first line
status: open
kind: test
stage: Tools
reported: 2026-12-29
source: Local lifecycle architecture review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests: residual_log.py (isolated source probe)
signature:
docs:
related: BUG-1998, BUG-2095
---

## Report
When multiple registered states survive a session reset, the lifecycle gate reports only the first owner. If
the first entry is the deliberately ignored warm-reset test fixture, the entire finding can disappear. A lone
real owner is still detected.

## Root cause
mods/coop/lifecycle.h:65-76 appends a newline per owner. mods/coop/session_glue.cpp:1085-1088 logs the list
verbatim. sporekit/log.cpp:238-246 writes one prefix and then the text with embedded line breaks.
tools/loggates.py:102,241-249 splits physical lines, matches the prefix only and exempts a single
test.planted_leftover entry. The combined fixture at tools/tests/gates_selftest.py:132 is already flattened,
as is the separate world warning at mods/coop/coop.cpp:440-447.

## Fix
Open. Emit one prefixed residual log per owner, or use a common single-line formatter for both boundaries with
explicit handling for long lists. Feed a real generated warning into the regression test and check both owner
orders.

## Verification
Compiled the production end_session and registry with synthetic state owners and a recording log sink. Ran the
real timed and scan functions. One ordinary entry triggered the gate and one planted entry did not. Two real
entries reported only the first. A planted entry followed by another owner produced no finding. Rejoining the
same physical lines into one restored the missing owner and triggered the gate.

## History
- 2026-12-29: Opened during architecture review of main at c4c41e0d.
