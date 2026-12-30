---
id: BUG-2166
title: Tribe Together can charge twice for a birth when food arrives in the same frame
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-29
source: Local review of Tribe Rivals
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l5b-buy
commits: c8cb3eeb
tests: tests/tribe_tests.cpp (test_bug2166_together_birth_payment_correlation)
signature:
docs:
related: BUG-0671, BUG-0824, BUG-0106
---

## Report
In Tribe Together a guest pays 10 food for a baby. If another guest contributes even one unit of food before the host next samples the pool, the relayed birth can deduct 10 again. Near the food floor it can instead reject the birth callback despite the earlier payment.

## Root cause
The host applies individual MSG_RES_ADD entries in mods/coop/shared.cpp:756-785. The separate tracker in tribe.cpp:3935-3976 infers a payment from the net decrease in shared stock between observations. A debit of 10 and gain of 1 between samples give only 9 units of purchase credit. At tribe.cpp:4248-4269 the relayed birth checks for the full 10. With no matching credit it deducts another 10 from the pool or rejects the callback if less remains. The fallback at 4371-4386 uses the same check.

## Fix
Separated simultaneous guest food gains from guest spends and correlated each Tribe Together birth request with its buyer and payment across `mods/coop/tribe_logic.h`, `mods/coop/tribe.cpp`, and `mods/coop/tribe_host.cpp`:

- Added `tribe_logic::BabyReceipt` (optional backward-compatible 10-byte trailing `TBBR` receipt carrying `buy_id` and `paid_food` appended after `wire::tribe_cmd::Command` on `MSG_TRIBE_CMD(CMD_BABY)` without modifying `net/messages.def`; legacy `0.8.15` hosts stop at `pos` and ignore trailing bytes) and `SettledBabyReceipt` replay deduplication in `TogetherBabyState`.
- Added `tribe_logic::parse_shared_food_totals()` and `tribe_logic::TogetherFoodTracker`, wired to `shared::status()` cumulative `from_guests=+G/S` totals in `mods/coop/tribe.cpp`. Guest spends are measured from gross spend deltas (clamped by `base_food + round(gained_d)` to prevent low-balance floor spoofing) rather than net stock decreases, so simultaneous guest gains (`+1` or `+10`) never erase a buyer's `-10` debit.
- Bound unambiguous guest baby payments to `(buyer, incarnation)` across active buys and waiting asks, kept 2-arg `consume_together_food_paid(int32_t, double)` strictly unattributed for `tribe_buildings.cpp`, and prevented host-local spends or another guest's spend from consuming a different buyer's birth credit.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan in `tests/tribe_tests.cpp` (`test_bug2166_together_birth_payment_correlation`) linking production `mods/coop/shared.cpp` (`SHARED_CORE_ONLY`) alongside `tribe_logic::TogetherFoodTracker` and `TogetherBabyState` across both `A-10`/`B+1` orders from 60 and 15, `+10` simultaneous gain, absent hut fallback, delayed payment, `CMD_BABY` receipt replay, host-local spend, cross-buyer spend isolation, low-balance floor spoof, and legacy 0.8.15 guests; live Wine lab check extending `coop_tribe_guest_baby` with a second contributing guest queued for integration pass.
switch: none (unconditional payment correlation and gross-spend accounting invariant for Tribe Together births)
- Pre-fix FAIL (ASan+UBSan against net-delta food tracking): `tribe_tests` reported `22 FAILED` (controls 1-2 passed; regressions failed for 60 with `A-10` and `B+1` in both orders giving 41 instead of 51, 60 with `B+10` giving 50 instead of 60, 15 with `A-10`/`B+1` rejecting birth at 6, absent hut fallback double-charge, delayed payment, receipt replay granting twice, host local spend, Bob's bound payment stolen by Alice, and legacy 0.8.15 guest simultaneous gain).
- Post-fix PASS (`c8cb3eeb`, ASan+UBSan): `tribe_tests: all passed`, `civ_tests: all passed`, `store_tests: all passed`.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `ratchet_lint.py`, `re_lint.py`, `docs_lint.py`, `labimpact.py --check`, `msg_manifest.py check`, and `refactor_oracle.py --verify`.

## History
- 2026-12-29: Opened from the review of c4c41e0d with isolated controls.
- 2026-12-30: Fixed in `c8cb3eeb` on `fix/l5b-buy` and verified under ASan+UBSan `tribe_tests` (linked with production `shared.cpp`) and Windows `-Werror` cross-build.
- 2026-12-30: released in 0.8.16.
