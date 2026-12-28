---
id: BUG-2122
title: Rejoin: a temporary read failure at first join replaces the remembered identity
status: open
kind: bug
stage: All
reported: 2026-12-27
source: Local follow-up review and isolated regression checks
role: guest
versions: 0.8.14 (main at 99cfca9b)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1135, BUG-1424
---

## Report
The previous identity of one remembered host can be replaced after a transient read failure at join time. The unrelated entries survive and the host-side progress may still exist under the previous identity.

## Root cause
The lookup path in rejoin.cpp:168-175 returns the same absence result for unreadable and missing data. With a fresh process and empty slot, join_token creates a new identity. After reading recovers, clear(true) saves the replacement at lines 296-309.

## Fix
Open. Propagate the read result to the caller. Retry lookup before a fresh join and avoid replacing a previous identity solely because it was unreadable on the first attempt.

## Verification
Remember two hosts, restart with an empty slot, fail the first ReadFile at join for a canonical address, then allow normal exit. In an isolated Win32 simulation the first identity differed both on join and after exit. Both the no-error control and failure only at exit preserved the original.

## History
- 2026-12-27: Opened during follow-up review of main at 99cfca9b. No live gameplay verification or fix yet.
