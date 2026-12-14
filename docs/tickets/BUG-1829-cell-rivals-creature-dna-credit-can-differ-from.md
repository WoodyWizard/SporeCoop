---
id: BUG-1829
title: Cell Rivals: Creature DNA credit can differ from the draft payout sent to the winner
status: fixed
kind: bug
stage: Cell, Creature
reported: 2026-12-13
source: Ticket regression audit
role: host
versions: 0.8.8.3
fixed_in: unreleased
branch: fix/ticket-regressions
commits: 626aac31
tests: tests/cell_rivals_tests.cpp, rivals_cell
switch: none (the old receipt rule could change the authoritative wallet, so the regression runs offline)
signature:
docs:
related: BUG-1552, BUG-1771, BUG-1817
---

## Report
The host could credit the wrong amount of Creature DNA after a guest won a Cell draft. The offline
test recorded a 75 DNA award. The ledger accepted a receipt before delivery and accepted both 74
and 76 after delivery. A mismatched receipt also changed the outstanding award.

## Root cause
`DraftPayoutLedger::ack` looked up the player key and accepted any positive amount. The delivery
flag only suppressed duplicate sends. The Cell faction handler passed the acknowledged amount
to `dna_credit_guest_bonus`, which updates the guest wallet or the shared pool in Creature Together.
The ledger behavior was reproduced in a native unit test. The wallet effect follows from the call path.

## Fix
Record the player key and amount in the receiving slot after a successful send. Require an exact
match on all three fields, consume that delivery once and credit the host's recorded amount.
Disconnect clears the slot's delivery while keeping the debt under the winner's key for a rejoin.
The wire format is unchanged.

## Verification
- FAIL on `15503125` with the regression cases in `test_draft_payout_ledger_and_ack` (3 failures in
  `out/ticket-audit/cell-before/cell_rivals_tests.log`).
- PASS with the fix in `out/ticket-audit/cell-after/cell_rivals_tests.log` (304 checks, ASan/UBSan).
  Additional cases cover a different slot, a different player with the same amount, disconnect,
  redelivery, duplicate receipts and session reset.
- PASS in out/lab/20261213-214302 for the Cell Rivals regression. The exact receipt checks run in the native test, without a live Creature transition.

## History
- 2026-12-13: reproduced during the ticket audit and verified the fix with native unit tests.
