---
id: BUG-2139
title: Lab suite omits the wallet adoption and first spice pickup regression cases
status: open
kind: test
stage: Civ, Space
reported: 2026-12-29
source: Local follow-up review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-2120, BUG-2128
---

## Report
Two standalone gameplay regressions that passed manually are absent from the lab registry. Selecting the normal
named scenarios does not exercise these branches.

## Root cause
tools/tests/coop_civ_own_money.py implements adopt_editor and defaults to main.
tools/tests/coop_space_colony_spice.py implements reload_pickup and requires an explicit case. The suite entries
at tools/tests/suite.py:1191 and 1646 invoke other cases.

## Fix
Open. Register both as named tests with their actual fixtures and durations. Include them in the affected-stage
selections. Verify that the test runner reaches the editor adoption and post-reload pickup checks on separate
isolated copies.

## Verification
Load the actual T from tools/tests/suite.py. Parse command arguments after normalizing both spellings of --case.
There were five Civ wallet entries (three default, off, old) and four colony spice entries (away, mirror, cap,
rivals). The two Python functions are present. Positive controls old and away were selected, while neither new
argument was present. This is a coverage finding, not a failed gameplay run.

## History
- 2026-12-29: Opened during the follow-up review of main at c4c41e0d.
