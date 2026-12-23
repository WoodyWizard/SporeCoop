---
id: BUG-2058
title: civ: ShowCommEvent & cCity* type confusion, geyser clamp/cancel, planner refund farm, Space colony guards, PayAs SEH, radar/FX leaks, and solo-save isolation
status: fixed
kind: bug
stage: Civ, Space
reported: 2026-12-22
source: internal-audit-0.8.10
role: both
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: 416a010f 5003ba0b
tests: make test
signature:
docs:
related:
---

## Report
civ_rivals.cpp dropped CreateCivCommEvent without ShowCommEvent, passed cCivilization* into cCity* arg2, missed civ-level alerts, and skipped hostile/allied checks on away Influence queue; civ_guest/host allowed premature 5000ms geyser captures and lost unreliable cancel packets; Together planner trusted msg.net_spend for infinite refunds and repaired ruins on move rollback; Space Colony Planner bypassed Space Rivals, space_other(), and owner checks; civ_wallet PayAs lacked SEH swap; skip_roster_tile_keep_radar lost minimap blips; g_trade_cash_fx leaked IVisualEffect*; unpause_tick broke Civ Rivals barrier/SaveGame; civ_arrival/own_captain/civ_own_designs corrupted separate Space saves and skipped Save & Quit vehicles.

## Root cause
Disassembly confirmed ShowCommEvent (0x00AEBE10), arg2 cCity* usage at 0x00CFF0AA, and purpose==4 slot remap at 0x00CEB5D4; code audit verified all planner, wallet, solo-save, and unpause_tick gaps.

## Fix
Hooked ShowCommEvent, passed nullptr for civ-level arg2, suppressed guest alerts in h_ShowCommEvent, and enforced hostile/allied validation on active/away Civ Rivals Influence; tightened geyser clamp <= 4500ms + reliable cancel rows; backed Together planner refunds by host-verified spend pools and restored move rollback ruined/hp/rot; gated Space Colony Planner on !in_space_rivals(), !space_other(), and owner pol; wrapped PayAs in CALL_GUARD + game::swap_open; preserved radar blips and released g_trade_cash_fx; exposed host_busy::rivals_barrier_holding() to unpause_tick; added !own_world::space_other() guards and stripped vehicles unconditionally in own_designs_save().

## Verification
PASS: make test (civ_tests, civ_rivals_tests, ASan/UBSan).
no-fail-run: audit fix verified via disassembly and host test suite.

## History
- 2026-12-22: opened and fixed in the pre-0.8.10 full codebase audit pass.
- 2026-12-22: released in 0.8.10.
