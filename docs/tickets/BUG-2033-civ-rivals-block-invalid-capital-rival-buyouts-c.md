---
id: BUG-2033
title: Civ Rivals: block invalid capital/rival buyouts cleanly, tear down trade routes and block influence on War, notify ICBM capital protection, shorten unwinnable Civ catch-up and debounce City Planner pause toasts
status: fixed
kind: bug
stage: Civ
reported: 2026-12-22
source: YouTube stream KxAADnVfWVk audit (2026-12-21)
role: both
versions: 0.8.8.7, 0.8.9
fixed_in: 0.8.10
branch: main
commits: d92c94aa
tests: tests/civ_tests.cpp, civ_buy_city, rivals_civ, rp_rivals_planners
switch: none (buyout/war-trade/planner-debounce guards)
signature:
docs:
related:
---

## Report
In Civilization Rivals: Economic buyouts against protected rival capitals or non-War rival cities could still enable the Buy UI and trigger a deceptive celebration glow or silent rejection; declaring War left existing trade routes, buy meters, economic trader orders, and TradeDelivery influence active; targeting or launching ICBMs/superweapons against protected rival capitals gave no player-facing explanation; brief Host peeks into City Planner spammed pause/resume toasts on Guests; and several Civ `MSG_NOTICE` strings remained unwrapped raw English.

## Root cause
1. `Simulator::cCity::CanBuyCity` (`0x00BD8110`, `__thiscall bool(cCity*, uint32_t buyer_pol)`) was not hooked to reject protected capitals/non-War rival cities, `h_CityBuy` only checked `is_host()` without user feedback, `civ_host.cpp` rejected blocked `CMD_BUYCITY` silently, and `cCivilization::FinishBuyCity` (`0x00BF0600`) plays celebration VFX on `[civ+0x440]` after `cCity_Buy` returns (and dereferences `[civ+0x440]` without a null check at `0xBF0693`, so clearing `+0x440` must happen before `FinishBuyCity` enters).
2. `sync_player_native_diplomacy()` did not remove trade routes, reset `+0x758/+0x75C` buy meters, or clear enemy-bound economic vehicle orders on War, and `h_CivRequestTrade` / `h_TradeDelivery` did not reject War pairs.
3. `h_CanTargetSW` and global superweapon launch hooks (`h_LaunchGlobalSW`, `h_LaunchFanaticalFrenzy`, `h_LaunchGlobalMerger`) silently blocked or exempted rival capitals without informing the player.
4. `host_busy.cpp` emitted City Planner pause/resume feed toasts immediately on frame 0 even for sub-second peeks.
5. Remaining `MSG_NOTICE` strings in `civ.cpp` and `civ_host.cpp` bypassed `i18n::tr(...)`.

## Fix
1. Hooked `Simulator::cCity::CanBuyCity` (`0x00BD8110`) in `civ_rivals.cpp` to return `false` (and clamp capital `+0x758/+0x75C` on Host) for player capitals, offline reserved capitals, and non-War rival cities; cleared `civ+0x440/+0x444` in `h_CivCommAction` before `FinishBuyCity` runs so blocked buyouts exit cleanly at `0xBF060C` with zero celebration glow; and added localized feedback (`i18n::tr("Rival capitals cannot be bought out")`) in `h_CivCommAction`, `civ.cpp::h_CityBuy`, and `civ_host.cpp`.
2. In `sync_player_native_diplomacy()` on Host during `Relation::War`, tore down enemy trade routes via `City_RemoveTradeRouteByPol`, zeroed matching `+0x758/+0x75C` buy meters, and cleared orders (`Vehicle_ClearOrders`) on economic vehicles targeting enemy pols; returned early / `0.0f` in `h_CivRequestTrade` and `h_TradeDelivery` when players are at War.
3. Added throttled `i18n::tr("Rival capital is protected from superweapons")` notices when `h_CanTargetSW` blocks targeting near a rival capital or when a global superweapon exempts protected rival capitals.
4. Added `civlogic::PlannerToastDebounce` (~1.5 s grace) in `civ_logic.h` and wired it into `host_busy.cpp` so brief City Planner peeks keep synchronous pause protection without emitting pause/resume toast spam.
5. Wrapped remaining raw English `MSG_NOTICE` strings in `civ.cpp` and `civ_host.cpp` with `i18n::tr(...)`.

## Verification
no-fail-run: live YouTube stream KxAADnVfWVk (02:33:00-02:49:50) + SporeApp.exe disassembly (`0xBD8110`, `0xBF0600`)
- Host `make test HOSTCXX=clang++` (10/10 parts incl. `civ_tests` buyout/war-trade/debounce checks): PASS
- Live SPORE-lab PASS: `20261222-125529` (`civ_buy_city`, `rp_rivals_planners`), `20261222-130347` (`rivals_civ`)

## History
- 2026-12-22: opened.
- 2026-12-22: fixed in d92c94aa; verified via `make test HOSTCXX=clang++` and live SPORE-lab (`20261222-125529`, `20261222-130347`, `20261222-130733`).
