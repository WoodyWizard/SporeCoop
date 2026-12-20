---
id: BUG-1913
title: The lobby colour test depends on the previous session palette
status: fixed
kind: test
stage: Tools
reported: 2026-12-19
source: Two consecutive runs of the first-start UI regression on lane 2
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 6dd8baf3
tests: ui
switch: none (test only)
signature:
docs:
related: BUG-0764, BUG-1914
---

## Report
The first lobby click was supposed to try the host's pink colour. Instead the guest
had yellow, so the first click selected blue and the second tried pink. The test reported
two timeouts. A preceding UI run had been interrupted after changing the guest to green.

## Root cause
Both instances read the lane's coop.ini. The first-start fixture reset the name but
retained the colour. With green in the file, the host took green and auto-assignment
gave the guest yellow. The scenario assumed the guest would start on blue.

## Fix
Start the temporary first-start configuration without the saved [coop] colour.
Restore the original configuration after the test. For an already running pair,
prepare the two colours explicitly. Before the real clicks, require both lobbies
to show pink for the host and blue for the guest.

## Verification
- FAIL in out/lab/20261219-124551. The host started green and the guest yellow.
  The checks for a pink refusal and a successful switch to green both timed out.
- PASS for these two checks in out/lab/20261219-124845 with the same lane and
  saved green preference. A new, separate reconnect check failed later in that
  run and is tracked in BUG-1914.
- PASS for 18 temporary configurations and a missing file in out/dec19/ini-matrix.log.
  The other section's name and colour stayed unchanged.

## History
- 2026-12-19: opened, corrected in 6dd8baf3 and verified.
- 2026-12-19: released in 0.8.9.
