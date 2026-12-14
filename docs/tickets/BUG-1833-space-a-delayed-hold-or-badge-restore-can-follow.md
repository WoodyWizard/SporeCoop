---
id: BUG-1833
title: Space: a delayed hold or badge restore can follow a recycled player slot after a same-frame replacement
status: fixed
kind: bug
stage: Space
reported: 2026-12-13
source: Ticket regression audit (BUG-0422, BUG-0810, BUG-1787)
role: host
versions: 0.8.8.3
fixed_in: unreleased
branch: fix/ticket-regressions
commits: 07b097c7
tests: tests/space_tests.cpp, tools/tests/coop_player_forget.py, player_forget
switch: core.player_forget
signature:
docs:
related: BUG-0422, BUG-0810, BUG-1787
---

## Report
A guest leaves before confirming a cargo or badge restore. If another player takes the same slot before
the next Space tick, a retry can send the first player's state to the new occupant.

## Root cause
On 15503125 the session can drop a stale connection and admit its replacement in one update. Both
callbacks run player_life::forget_all, but only the colony store registered for those events. The cargo
and badge stores polled the roster, so they never saw the slot empty. Both allowed multiple keys on
one slot. A restore without an answer retried after ten seconds based on the slot alone.

## Fix
Register both stores for leave and join. Unbind the slot and cancel the retry while retaining the
keyed entry for its owner. Bind exclusively on a new report and clear the displaced restore flag.
The existing core.player_forget switch controls the event callbacks.

## Verification
- FAIL on 15503125: out/ticket-audit/space-before.log, hold and badges. A native probe used the two
  stores' player_life registrations, both forget events, and KeptStore::tick at +11 s. Both retried.
- PASS after the change: out/ticket-audit/space-slots.log, hold and badges. Neither retried. The
  separate contract failures in this intermediate run are BUG-1828.
- FAIL with the previous header and PASS with the new one: out/ticket-audit/slot-tests-before.log and
  out/ticket-audit/slot-tests-after.log. The exclusive bind retires the old restore even after a missed
  event, and a later rejoin on another slot gets the original state. Native ASan and UBSan tests.
- The player_forget lab scenario now checks both stores register a live binding before testing cleanup.
- PASS in out/lab/20261213-214302. The host showed both stores bound, both cleared on leave and both bound again on rejoin. Same-frame substitution was exercised by the probe.

## History
- 2026-12-13: opened and reproduced in the ticket regression audit.
- 2026-12-13: fixed in 07b097c7 and checked with native regressions.
