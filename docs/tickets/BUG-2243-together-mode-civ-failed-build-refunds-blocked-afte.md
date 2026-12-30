---
id: BUG-2243
title: Together-mode Civ failed-build refunds are blocked after external shared wealth gains
status: fixed
kind: bug
stage: Civ
reported: 2026-12-30
source: Full nightly live lab sweep (20261230-121401 civ_build_refund)
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/coop-815-integration
commits: e7e80147
tests: tests/civ_tests.cpp, civ_build_refund
switch: none (SharedSpendPool accounting invariant; civ.build_refund still governs refund enablement)
signature: "planner sync building of player 1 not built here (no free slot): 0 back to the money"
docs:
related: BUG-0807, BUG-1581, BUG-1724, BUG-2015
---

## Report
In Civilization Together mode, when a guest's building purchase fails on the host (for example, no free building slot) after any external shared-money gain (shared spice/trade income or `coop.res add money`), the host refunds 0 instead of the building's cost even after the guest's `MSG_RES_ADD` deduction arrives.

## Root cause
`sync_shared_spend_pool()` in `mods/coop/civ.cpp` computed `ext_drop = g_shared_w_last - cur` and updated `g_shared_spend_pool = std::clamp(g_shared_spend_pool + ext_drop, -100000.0, 100000.0)` for both positive and negative `ext_drop`. Any external wealth increase outside `h_AddMoney` (shared income or `coop.res add money`) produced a large negative `ext_drop` that drove `g_shared_spend_pool` deep below zero (for example `-73000`), causing subsequent `MSG_RES_ADD` guest spends (`+1600`) to remain `<= 0.5` and permanently blocking `g_shared_pending_refunds` from paying out.

## Fix
- Extracted `civlogic::SharedSpendPool` in `mods/coop/civ_logic.h` and wired `mods/coop/civ.cpp` to use it.
- Ignored external wealth increases (`ext_drop <= 0.5`) in `note_external_drop()` so shared income never drives the refund backing pool negative, while still requiring verified positive `ext_drop` guest spends or verified destroyed-building sell credit.
- Bounded `sell_refund` credit in `note_settled()` to `min(sell, built + failed_want)` and passed `total_failed_want` from `host_apply_planner_sync()`, preventing pure building sells from creating phantom refund credit in any packet order.
- Added 6 unit tests in `tests/civ_tests.cpp` covering external income before failed build, fake-refund refusal, pure building sell, sell+build combinations in both packet orders, and mixed success/failure builds.

## Verification
- Pre-fix live FAIL: `out/lab/20261230-121401/civ_build_refund.log` (`spent 3200.0, a house 1600.0`, `0 back to the money`, `build_refunds=0/0`).
- Post-fix unit PASS: `build/host/asan-ubsan/civ_tests` (`civ_tests: all passed`).
- Post-fix live Wine PASS: `out/lab/20261230-144823/civ_build_refund.log` (`RESULT: OK` in 101 s, 0 faults, 0 log-gate findings).

## History
- 2026-12-30: Discovered and root-caused during full 1,270-test nightly sweep (`20261230-121401/civ_build_refund`).
- 2026-12-30: Fixed via `civlogic::SharedSpendPool` in `mods/coop/civ_logic.h` and `mods/coop/civ.cpp`.
- 2026-12-30: released in 0.8.16.
