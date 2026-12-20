---
id: BUG-1979
title: Tribe: cooling down a selected tool redirects guest input to unselected members
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-19
source: Follow-up to BUG-1974, isolated guest HUD selection replay
role: guest
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 5dfb1cec
tests: tests/tribe_tests.cpp
switch: none (guest selection logic replayed on both revisions)
signature:
docs:
related: BUG-1561, BUG-1683, BUG-1974
---

## Report
A guest selects one of two fighters with the same weapon. While the selected member is on
cooldown, the HUD offers a ready ability and clicking it orders the other fighter to act.
The same issue affects two musicians with the same instrument.

## Root cause
Both guest selection paths fell back to all matching members when the selected list of
ready members was empty. This also happened when a selected member had the right tool
but was waiting for its cooldown. The wrong ID was already in the command sent to the
host, independently of the stale-target case in BUG-1974.

## Fix
Share one matching rule between combat and performance. An eligible selected member
with the right tool takes priority even while cooling down. Keep the RTS-07 fallback
when no eligible selected member has that tool. The HUD and input use the same result.

## Verification
- FAIL before 5dfb1cec in an isolated replay of the guest selection functions. With a
  selected member on cooldown and a second ready member holding the same tool, the
  returned ready list contained the second ID for tool 1 and tool 4.
- PASS in all eight cases after 5dfb1cec, including ready selections and the fallback
  with a different tool or no selection. The replay used mocked guest selection data.
- PASS tests/tribe_tests.cpp under ASan and UBSan. Tests exercise both snapshot orders,
  a ready foreign member, a missing tool, cooldown and a different selected tool.

## History
- 2026-12-19: reproduced in isolation and fixed in 5dfb1cec.
- 2026-12-19: released in 0.8.9.
