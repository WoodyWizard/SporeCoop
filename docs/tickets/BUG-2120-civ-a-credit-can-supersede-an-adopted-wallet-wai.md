---
id: BUG-2120
title: Civ: a credit can supersede an adopted wallet waiting for editor exit
status: open
kind: bug
stage: Civ
reported: 2026-12-27
source: Local follow-up review and isolated regression checks
role: both
versions: 0.8.14 (main at 99cfca9b)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1482, BUG-1500
---

## Report
An active guest can lose the adopted balance when the host credits the guest during an editor visit. The host saves the incorrect amount after accepting the next report.

## Root cause
The deferred K_SET is skipped if K_ADD advances g_applied before tick (civ_wallet.cpp:722-753,831-845). The add uses the previous balance. The report for the newer sequence is accepted at lines 683-699 and the difference is recorded as spending.

## Fix
Open. Preserve the authoritative pending base and apply later credits to that base in order. Publish the resulting sequence only after all preceding operations were applied.

## Verification
Adopt 23500 over 2500 in Together with own money enabled. While the guest is editing, deliver K_SET sequence 2 and K_ADD sequence 3 for 100. The extracted handlers and real ledger produced 2600 instead of 23600 after return, report, save and reload. The same result occurred when the credit arrived before the first return tick. Controls without a credit retained 23500 and rejected the old sequence 1 report.

## History
- 2026-12-27: Opened during follow-up review of main at 99cfca9b. No live gameplay verification or fix yet.
