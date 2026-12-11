---
id: BUG-1725
title: "Civ Rivals Parity: guest superweapon unlock ordering, comm City-Buy & Tribute/War-Gift divisors, newly captured city h_CityIsPlayer, SetOrder type 8 attack gate"
status: fixed
kind: bug
stage: Civ
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, Late Stages (Civ, Space, Squadron, GA), Wave 1 + Wave 2 Verified)
role: both
versions: 0.8.7.2
fixed_in: 0.8.7.3
branch: main
commits: 3ac8524b
tests: make test, rivals_civ, rivals_civ_spec_sw
switch:
signature:
docs:
related: BUG-1640, BUG-1688, BUG-1690
---

## Report
Four verified Civ Rivals gameplay parity and native-contract bugs:
1. **[HIGH - GUEST SUPERWEAPON UNLOCKS USE HOST CARDS] `mods/coop/civ_rivals.cpp:2698, 2721-2727, 1995-2042` (`CIV-08`):** In `host_ensure_assignments`, both `apply_city_specialty` (`line 2698`) and `thiscall<void>(a_CivRefreshUnlocks, gc)` (`line 2723`, added by `BUG-1688`) execute BEFORE `g_nations[pl.id] = ...` is written on line `2727`. Inside `h_CivRefreshUnlocks` (`line 2000`), `player_of_pol` returns `-1`, so `o_CivRefreshUnlocks` reads Host's consequence cards instead of Guest's cards, leaving Guest's unique superweapons locked on Host until Guest captures a 2nd city.
2. **[HIGH - BROKEN GUEST COMM CITY-BUY & 3x-8x WRONG TRIBUTE/WAR-GIFT SCALING] `mods/coop/civ_rivals.cpp:2292-2315` (`CIV-10`):**
   - `objdump` confirms `cCivilization::FinishBuyCity` (`0x00BF0600`) reads `[actor_civ + 0x440]` (pending target `cCity*`) and returns immediately as a no-op if null, while `0x758330B8..BD` are City-Buy price-bid actions writing `[actor_civ + 0x444]`. On Host, `+0x440/+0x444` are never populated from Guest's negotiation, so bid clicks apply bogus relation events and accept clicks silently do nothing.
   - `objdump` confirms native Tribute (`0x23A2D684`, `0x00CFF775`) uses `amt / 400` (`amt / 800` at war) and Gifts (`0x00CFFAE4`) use `amt / 100` (`amt / 300` at war). Line `2298` unconditionally passes `amt / 100.0f`, giving Guests 3x-8x native diplomacy gain.
3. **[MEDIUM - `h_CityIsPlayer` FALSE DURING NEW CAPTURE] `mods/coop/civ_rivals.cpp:1792-1803` (`CIV-18`):** On a Civ Rivals Guest, when `guest_cities` calls `a_ChangeOwner(c, my_pol, 0, 0)` on a newly captured city before the next `tick()`, `g_my_city_ptrs` is non-empty (contains the capital) so `h_CityIsPlayer` takes the fast path `g_my_city_ptrs.count(city) != 0` and returns `false` during `cCity::ChangeOwner`.
4. **[MEDIUM - `SetOrder` TYPE 8 BYPASSES NEUTRAL/ALLY ATTACK BLOCK] `mods/coop/civ.cpp:801, 819`, `mods/coop/civ_host.cpp:1500` (`CIV-19`):** Civ Rivals attack-order gating checks only `type == 1 || type == 2 || type == 3`. `objdump` (`0x00CF3F05`, `0x00CF406A`) confirms Spore emits `cVehicle::SetOrder(target, 8, 1)` for derrick/target capture/raid orders, bypassing `block_attack_order` and `notify_attack_blocked`.

## Root cause
Initialization ordering mistake in `BUG-1688`, incomplete native reverse engineering of City-Buy and Tribute/Gift divisors in `BUG-1640`, stale tick-only cache in `h_CityIsPlayer`, and incomplete order-type whitelist.

## Fix
- Populate `g_nations[pl.id]` BEFORE calling `apply_city_specialty` and `a_CivRefreshUnlocks(gc)` (or call `a_CivRefreshUnlocks` immediately after writing `g_nations[pl.id]`).
- Relay `city_idx` and `offer_price` on Guest City-Buy comm accept, validate `CanBuyCity` and `offer_price >= GetBuyPrice` on Host, remove the bogus `0x758330B8..BD` relation branch, and match native war-aware divisors (`/400`/`/800` for Tribute, `/100`/`/300` for Gifts).
- Insert `city` into `g_my_city_ptrs` (or invalidate `g_my_city_ptrs`) right before/after `a_ChangeOwner` on Guest in `civ_guest.cpp`, or check `pol_of(city) == guest_my_pol()` when absent from cache.
- Include `type == 8` (and any non-move/non-trade hostile order) in `block_attack_order` checks at `civ.cpp:801, 819` and `civ_host.cpp:1500`.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (rivals_civ, rivals_civ_spec_sw (20261210-200837), 0 faults).
- Unit tests in `tests/civ_tests.cpp` for Tribute/Gift war divisors and order-type gating.
- Live SPORE-lab `rivals_civ` run verifying Guest superweapon unlocks on 1-city start, City-Buy comm accept, and Neutral/Ally derrick order blocking.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
