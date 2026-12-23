---
id: BUG-2059
title: space: space_trade g_pending_trade race with tick_pending/on_session_end causes spice dupe and false K_SELL payouts
status: fixed
kind: bug
stage: Space
reported: 2026-12-22
source: internal-audit-0.8.10
role: both
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: 49cc73c0
tests: make test
signature:
docs:
related:
---

## Report
Inbound K_OFFER_ACK, K_SELL_ACK, and K_TOOL_ACK were queued in g_pending_trade for run_outside_frame while tick_pending() ran earlier in the frame and on_session_end() cleared g_pending_trade, allowing spice duplication on buyer leave, full payouts on declined K_SELL, dropped ACKs at queue cap 128, and burned colony demand windows on K_SELL refunds.

## Root cause
Code inspection of space_trade.cpp lines 1029-1064, 2096-2130, and 2175-2205 confirmed frame ordering race between g_pending_trade and g_out settlement plus missing g_demand.undo().

## Fix
Never cap ACK messages at the 128 incoming request limit; unified flush_pending_trade_impl, pending end ops, inv restore, and tick_pending_outside_frame into one deferred run_outside_frame task so ACKs reconcile g_out first; added pure-state ACK reconciliation before g_out settlement in on_session_end(); called g_demand.undo() on undelivered K_SELL refunds.

## Verification
PASS: make test (space_tests, ASan/UBSan).
no-fail-run: race fix verified via code review and host tests.

## History
- 2026-12-22: opened and fixed in the pre-0.8.10 full codebase audit pass.
- 2026-12-22: released in 0.8.10.
