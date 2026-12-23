---
id: BUG-2056
title: rivals: 2^N Draft payout dupe, Cell->Creature double payout, offline #1 catch-up winner, and fail-open GD-41/Protect
status: fixed
kind: bug
stage: All
reported: 2026-12-22
source: internal-audit-0.8.10
role: both
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: 062c9bbd
tests: make test
signature:
docs:
related:
---

## Report
persist_slot_before_leave added += pending_payout onto already-saved payout_by_key (2^N doubling on rejoin), and missing payout_by_key erase left Cell->Creature double payout; disconnecting #1 finisher during catch-up kept winner pointing to offline slot; host_apply_influence failed open whenever npc_id was absent from on_npc_ui_list.

## Root cause
Code inspection and simulation confirmed persist_slot_before_leave double-added persisted payout, take_pending_payout did not erase payout_by_key after peer removal, on_player_leave skipped slot clear for stable-key finishers, and rivals.cpp lines 1157-1195 passed through when !found.

## Fix
Made persist_slot_before_leave overwrite idempotently and added erase_persisted_payout_for_slot using g_slot_keys fallback; added Race::best_present_finisher() and promoted live finishers on #1 disconnect; rejected npc_id == 0 and unknown shared-planet factions upfront in rivals.cpp paired with fail-closed stage callbacks across all 4 Rivals stages.

## Verification
PASS: make test (rivals_tests including offline #1 finisher promotion regression test, ASan/UBSan).
no-fail-run: audit fix verified via unit tests.

## History
- 2026-12-22: opened and fixed in the pre-0.8.10 full codebase audit pass.
- 2026-12-22: released in 0.8.10.
