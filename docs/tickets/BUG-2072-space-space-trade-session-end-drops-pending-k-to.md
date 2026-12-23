---
id: BUG-2072
title: space: space_trade session-end drops pending K_TOOL/K_SELL & Tier-3 rank -1 tools, and space_rivalry drops Host budget delta outside Space
status: fixed
kind: bug
stage: Space
reported: 2026-12-23
source: teamwork-audit-0.8.10
role: both
versions: 0.8.10
fixed_in: 0.8.10.1
branch: main
commits: 3811ba6a
tests: make test
signature:
docs:
related:
---

## Report
Two Space economy bugs on v0.8.10: (1) space_trade::on_session_end() discarded non-ACK K_TOOL/K_SELL entries in g_pending_trade, read torn-down rivalry/settings/Session globals, and flush_pending_end_ops() checked gift_denied() at rank -1 before the out-of-Space g_owed fallback (incomplete BUG-2059); (2) space_rivalry::apply_pending_money_task() cleared g_pending_host_money unconditionally even when Host was transiently outside Space or !money_ptr().

## Root cause
Code inspection confirmed ordering between on_session_end() and teardown of rivalry/settings/Session plus unconditional g_pending_host_money.clear() in space_rivalry.cpp.

## Fix
Reconciled pending K_TOOL/K_SELL into PendingEndOp::ToolDeliver/SaleDemand before clearing g_pending_trade, snapshotted session/rivalry/settings metadata in defer_trade_msg(), added classify_end_tool_deliver() and Owed::check_rank/rivals for deferred out-of-Space rank validation, and added partition_pending_host_money() retaining same-epoch Host budget deltas when transiently out of Space.

## Verification
PASS: make test (space_tests, space_rivals_tests 319 passed, ASan/UBSan).
no-fail-run: Teamwork audit fixes verified via unit tests and Gate 1/2.

## History
- 2026-12-23: opened and fixed in the post-0.8.10 Teamwork audit pass.
- 2026-12-23: released in 0.8.10.1.
