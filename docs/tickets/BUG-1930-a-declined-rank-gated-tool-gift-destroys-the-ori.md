---
id: BUG-1930
title: A declined rank-gated tool gift costs the original owner charges
status: fixed
kind: bug
stage: Space
reported: 2026-12-19
source: Two rank-zero empires and the Monolith gate from BUG-1814 and BUG-1869
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: ea9152f6
tests: space_trade_rank
switch: trade.rank_refund
signature:
docs:
related: BUG-1814, BUG-1869
---

## Report
Two rank-zero empires try to transfer a Monolith charge. The receiving empire correctly refuses it. The sender loses the charge anyway.

## Root cause
The tool insertion helper applied the recipient's rank gate to a local refund as well. That gate could block the return of an item already owned by the sender.

## Fix
Check the rank for new gifts on receipt. Returning an existing reservation to its owner bypasses that check. The slot and ammo limits still apply.

## Verification
- FAIL in out/lab/20261219-130545. After the refusal the sender had three charges and the guest had none.
- PASS in out/lab/20261219-130834. Sending one charge and then all four left all four with the original owner after each refusal. Both games reported zero faults.

## History
- 2026-12-19: opened, corrected in ea9152f6 and verified.
- 2026-12-19: released in 0.8.9.
