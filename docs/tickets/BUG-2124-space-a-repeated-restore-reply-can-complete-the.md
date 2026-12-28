---
id: BUG-2124
title: Space: a repeated restore reply can complete the next batch early
status: open
kind: bug
stage: Space
reported: 2026-12-27
source: Local follow-up review and isolated regression checks
role: host
versions: 0.8.14 (main at 99cfca9b)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1132, BUG-1578
---

## Report
The host can save a partial roster as complete while the guest is still restoring the last colony. A later full roster repairs it if the session continues.

## Root cause
KeptDone has no batch identifier. At space_map.cpp:1283 the host calls done with serial checking disabled. The guest acknowledges a retried completed batch at lines 1317-1323. After the original reply has started batch two, the duplicate is interpreted as a reply to batch two.

## Fix
Open. Correlate completion with the current transfer and batch. Retain the previous complete roster until the final batch is confirmed and test a disconnect during a retry.

## Verification
Restore 201 planets in FIFO order. Finish the first batch at 9.95 s and let the host retry it at 10.01 s before receiving the first reply. Deliver both replies and make planet 201 wait. At the next roster and save the extracted handlers persisted 200 IDs. Without the retry they kept 201. After the wait ended both controls converged to 201.

## History
- 2026-12-27: Opened during follow-up review of main at 99cfca9b. No live gameplay verification or fix yet.
