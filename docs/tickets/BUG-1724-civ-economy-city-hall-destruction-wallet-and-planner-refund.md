---
id: BUG-1724
title: "Civ Economy & Planner Integrity: City Hall destruction crash, ruined-building sell & 100% Rivals refund, wallet K_REPORT/build-refund printers, cross-world wallet leak"
status: fixed
kind: crash
stage: Civ
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, Late Stages (Civ, Space, Squadron, GA), Wave 1 + Wave 2 Verified)
role: host
versions: 0.8.7.2
fixed_in: 0.8.7.3
branch: main
commits: 3ac8524b
tests: make test, rivals_civ, rivals_civ_spec_sw
switch:
signature:
docs:
related: BUG-1581, BUG-1640, BUG-1682
---

## Report
Three verified economy, city-integrity, and persistence bugs in Civ Together and Civ Rivals:
1. **[CRITICAL - CITY HALL DESTRUCTION CRASH, RUINED SELL & 100% REFUND] `mods/coop/civ.cpp:4545-4589, 4622-4642, 4733-4736, 4916-4981` (`CIV-07`):**
   - Both `host_apply_planner_sync::find_bld` (`line 4545`) and `kCmdPieAction::find_bld` (`line 4920`) iterate `city + kCityBuildings` (`+0x340`, which includes the City Hall `0x018EA1EB` at `city + 0x320`) without excluding City Hall. Sending `PieOp::SellBuilding`/`DemolishBuilding` or planner `removed` targeting the City Hall calls `cCity::DestroyBuilding` (`0x00BE3530`), which destroys the hall unconditionally and causes native callers (`0x00BE5D6E`, `0x00BD9819`, `0x00BDC3C2`) to dereference `[city + 0x320]` -> crash.
   - `PieOp::SellBuilding` (`4968-4978`) does not check `F<int>(b, kBuildingState) != 2`, letting Guests sell ruined buildings for 50% cash.
   - `host_apply_planner_sync` (`4574-4577, 4622, 4641, 4733-4735`) credits `applied_rem_refund` and `turrets_removed_ok * kDefaultTurretCost` at 100% instead of native 50% (including ruined buildings), enabling lossless refund cycling in Civ Rivals.
2. **[CRITICAL - INFINITE SPOREBUCKS IN TOGETHER MODE] `mods/coop/civ_wallet.cpp:379-389`, `mods/coop/civ_wallet_logic.h:114-123`, `mods/coop/civ_host.cpp:1557-1574`, `mods/coop/civ.cpp:4501-4527, 4669-4695` (`CIV-06`):**
   - `civ_wallet` `K_REPORT` accepts any `money` in `[0, 1e8)` and any `applied >= acked` without bounding `applied` by highest sent `seq`, letting a Guest send `{0xFFFFFFFF, 99999999.0}` to set its Host wallet to `$99,999,999` and erase pending charges.
   - `CMD_BUILD` (`civ_host.cpp:1568-1573`) and `kCmdPlannerSync` (`civ.cpp:4512-4522, 4670-4694`) refund guest-supplied `paid` / `ab.price` (up to `$3.2M` per packet) on invalid `ci`, unowned cities, or failed placements without verifying building catalog cost or that any spend occurred.
3. **[HIGH - CROSS-WORLD WALLET STORE CORRUPTION] `mods/coop/civ_wallet.cpp:452-464` (`CIV-13`):** When Host switches from Civ World A to Civ World B while guests remain connected, `civ_wallet::tick()` calls `host_store_tick()` (which switches `g_kept` to World B) BEFORE checking `if (e != g_host_epoch)` (`line 458`), which then executes `keep(g)` on World A's `g_guests` entries, permanently overwriting World B's persisted wallet store with World A's balances.

## Root cause
Missing City Hall/ruin/sell-multiplier invariants in planner/pie handlers, blind trust of client-reported wallet balances and build prices, and inverted world-switch vs epoch-flush ordering in `civ_wallet::tick()`.

## Fix
- Reject `bl == F<void*>(city, 0x320)` and require `type_for_noun(game::noun_id(bl)) != 0` in both `find_bld` helpers; skip refunding ruined buildings (`kBuildingState == 2`); apply the native `0.5f` sell multiplier to verified planner removal refunds.
- In `civ_wallet`: bound `applied <= last_sent_seq`, cap positive `K_REPORT` jumps against Host-known income/refunds, and in `CMD_BUILD`/`kCmdPlannerSync` never refund invalid `ci`/unowned cities/unwhitelisted nouns and cap refundable prices to authoritative catalog costs.
- In `civ_wallet.cpp`: flush `keep(g)` for World A BEFORE switching `g_store_serial` to World B, and reset `g_host_epoch` + clear `g.have` without writing World A balances into World B's `g_kept`.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (rivals_civ, rivals_civ_spec_sw (20261210-200837), 0 faults).
- Unit tests in `tests/civ_tests.cpp` covering City Hall exclusion, 50% sell multiplier, ruined-building `$0` refund, `civ_wallet_logic` `applied` bounds, and cross-world `civ_wallet` switch.
- Live SPORE-lab `civ` and `rivals_civ` runs.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
