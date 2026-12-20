---
id: BUG-1929
title: Civ Rivals retains editor gifts, trade prompts and Influence cooldowns for departed recipients
status: fixed
kind: bug
stage: Civ
reported: 2026-12-19
source: Regression audit of BUG-1701, BUG-1723 and BUG-1781
role: host
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: a3f84246
tests: tests/civ_rivals_tests.cpp
switch: none (native lifecycle probe compared with the source at 47644c2e)
signature:
docs:
related: BUG-1701, BUG-1723, BUG-1781
---

## Report
A new Civ Rivals player could inherit queued alliance or diplomacy gifts, a trade prompt and Influence cooldowns from a previous occupant of the same slot.

## Root cause
Editor queues checked only the sender on departure. Incoming gifts kept a reservation against the sender. The queue also debited the cached balance before checking capacity. Prompt maps and several cooldowns still referenced the departed player.

## Fix
Cancel outgoing and incoming gifts and restore only the surviving sender’s cached reservation. Check both assigned slots and capacity before reserving funds. Drop targeted prompts and reset slot-specific trade and gift cooldowns when the player leaves.

## Verification
- FAIL at 47644c2e in `out/dec19b/tribe/probe-before.log`. Incoming requests survived recipient departure. A full 64-item queue reduced available funds, and old prompts and Influence cooldowns remained.
- PASS in `out/dec19b/tribe/probe-after.log` under ASan and UBSan. The sender recovers the cancelled reservation, other gifts survive, and full queues reserve nothing. The native suite checks that repeating cleanup does not refund twice in `out/dec19b/tribe/civ_rivals-after.log`.

## History
- 2026-12-19 Reproduced on a native harness with simulated game objects and fixed.
- 2026-12-19: released in 0.8.9.
