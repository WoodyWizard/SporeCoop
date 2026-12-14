---
id: BUG-1835
title: Space: a deferred contract result uses the next session role for the original payout
status: fixed
kind: bug
stage: Space
reported: 2026-12-13
source: Ticket regression audit of BUG-0427, BUG-0694, BUG-1785 and BUG-1828
role: both
versions: 0.8.8.3
fixed_in: unreleased
branch: fix/ticket-regressions
commits: 7359dc94
tests: tests/space_tests.cpp
switch: none (the native probe replaces the session role between receipt and callback)
signature:
docs:
related: BUG-0427, BUG-0694, BUG-1785, BUG-1828
---

## Report
A host disconnecting before a queued result was paid could lose the shared payment. A guest
starting a new session as host could receive a payment or tool belonging to the previous host.
The ordering was reproduced with a simulated session, without forcing a live role change.

## Root cause
The deferred result stored a list of crew slots. The main-loop callback consulted the current
slot, host flag and game mode. A new session can change all three while the same Space world
remains open. The world serial alone cannot identify the original participant.

## Fix
Determine crew membership, budget responsibility, mode and display names when the result arrives.
Keep the world check and look up the player's restored inventory and rank when applying the result.

## Verification
- FAIL with the original queue in out/ticket-audit/role-before.log. Five checks failed across
  host disconnect, a crew guest becoming host and a non-participant becoming host.
- PASS in out/ticket-audit/role-after.log. All eight checks passed, including dropping a result
  after changing worlds. The probe compiled the production queue and payout callbacks with a
  stub game and frame loop. The portable tests also cover co-op and Rivals payment rules.
- PASS in out/lab/20261213-215715 for the normal guest reward path with the updated queue.

## History
- 2026-12-13: opened, reproduced and fixed in 7359dc94.
