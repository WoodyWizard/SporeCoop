---
id: BUG-2218
title: The session lifecycle log gate loses residual owners after the first line
status: fixed
kind: test
stage: Tools
reported: 2026-12-29
source: Local lifecycle architecture review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/coop-815-integration
commits: c1702818
tests: tools/tests/gates_selftest.py tests/core_tests.cpp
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
Added `lifecycle::left_entries(Scope)` in `mods/coop/lifecycle.h` and updated both `end_session()` in
`mods/coop/session_glue.cpp` and `world_id_tick()` in `mods/coop/coop.cpp` to emit one prefixed `SK_WARN` log
line per residual owner. Also updated `tools/loggates.py` `scan()` to fold unprefixed continuation lines after
`lifecycle: residual` for compatibility with older multiline logs, keeping `test.planted_leftover` exemption
strictly scoped to sole planted entries.

## Verification
- Pre-fix FAIL (`ef3ed5af`, `residual_log.py`): `owners=('first', 'second')` reported only `['first']`;
  `owners=('test.planted_leftover', 'second')` produced `[]` (real owner lost).
- Post-fix PASS (`c1702818`): compiled production `end_session` + `loggates.scan` reports `['first'], ['second']`
  for two ordinary owners, `['second']` for both `(planted, second)` and `(second, planted)`, `[]` for sole
  planted owner, and `[]` for clean teardown; `tests/core_tests.cpp` (ASan+UBSan) and `tools/tests/gates_selftest.py`
  both pass.

## History
- 2026-12-29: Opened during architecture review of main at c4c41e0d.
- 2026-12-30: Fixed in c1702818 on fix/coop-815-integration; verified with `core_tests` (ASan+UBSan) and `gates_selftest.py`.
- 2026-12-30: released in 0.8.16.
