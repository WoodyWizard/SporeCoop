---
id: BUG-1717
title: "Tribe Rivals: LocalHint wire drop, player-recipient gift basket spoof, unchecked remote RaidFood, kRaidFoodFloor food dupe, and uncapped away FoodDelta"
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, Early Stages (Cell, Creature, Tribe), Wave 1 + Wave 2 Verified)
role: both
versions: 0.8.7.2
fixed_in: 0.8.7.3
branch: main
commits: 3ac8524b
tests: make test, rivals_tribe, rivals_tribe_abilities_pets, rivals_tribe_wipe
switch:
signature:
docs:
related: BUG-1644, BUG-1660, BUG-1681, BUG-1702
---

## Report
1. **[HIGH - BROKEN PROTOCOL] `TRIBE-03` (`mods/coop/tribe_rivals_logic.h:1276, 1317`, `mods/coop/tribe_rivals.cpp:581, 2402`):** `CustomOp::LocalHint = 8` was added in `BUG-1644`, but `read_food_sync` (`:1317`) still rejects `op > (uint8_t)CustomOp::ChiefRespawn` (`7`). Every `LocalHint` packet is dropped on Guests and `tribe_rivals.cpp:2402` is dead code.
2. **[HIGH - 3-4P / GUEST->HOST GIFT BROKEN] `TRIBE-06` (`mods/coop/tribe.cpp:853-869`, `h_BTBundleNodeTick`):** Verified via `objdump` on `BT_BundleNodeTick` (`0x00DBCFF5..0x00DBD089`): Spore calls `GetPlayerTribe()` as the gift **giver** (`ebp`) and applies `0x0530CF06` between `recipient_tribe` and `ebp`. `h_BTBundleNodeTick` (`:859`) explicitly restricts spoofing to `!tribe_rivals::is_player_owned_tribe(ct)`. When Guest 1 drops a gift basket at Guest 2's village, Host gets Guest 1's gift credit; when Guest 1 drops one at Host's village, Spore evaluates Host-vs-Host self-relationship and drops the gift/ceasefire.
3. **[HIGH - REMOTE FOOD THEFT EXPLOIT] `TRIBE-07` (`mods/coop/tribe_rivals.cpp:2311-2327, 1782-1811`):** Host's `SK_PVP_HIT` (`PvpHitKind::RaidFood`) handler invokes `host_try_war_food_raid(from, m.victim_pid, want)` checking only `at_war`, `!is_immune`, and 3 s cooldown, with zero check that any citizen of `from` is alive or near `victim`'s main hut. Any Guest at war can remotely drain 10 food every 3 s from across the map.
4. **[HIGH - FOOD DUPLICATION EXPLOIT] `TRIBE-08` (`mods/coop/tribe_rivals.cpp:1204-1216`, `h_ApplyRel`):** Verified via `objdump` on `BT_BundleNodeTick` (`0x00DBCE85..0x00DBCF14`): Spore creates the stolen food bundle and subtracts victim food BEFORE calling `ApplyRelationship(..., 0x0530CF02, 1.0f)`. `h_ApplyRel` (`:1210-1214`) then unconditionally refills victim food back to `kRaidFoodFloor` (`10`) while the raider still carries and deposits the stolen bundle, creating +10 net food out of thin air per raid.
5. **[MEDIUM - UNCAPPED AWAY FOOD EXPLOIT] `TRIBE-12` (`mods/coop/tribe_rivals.cpp:2171-2222, 2385-2401`):** While Host is in Tribal Outfitter, Host queues up to 64 `FoodDelta` ops of up to `+500` each (`+32,000` food), and during the 5 s post-editor grace window (`:2393`) applies unlimited `+500` `FoodDelta` packets with zero rate limit or cumulative cap.

## Root cause
Incomplete wire-codec range update, over-restrictive recipient filter in `h_BTBundleNodeTick`, post-hoc floor clamping, and missing authority/budget caps on `RaidFood` and `FoodDelta`.

## Fix
- Update `tribe_rivals_logic.h:1317` upper bound to `CustomOp::LocalHint`.
- In `tribe.cpp:859`: replace `!tribe_rivals::is_player_owned_tribe(ct)` with `giver && giver != ct && giver != player_tribe()`.
- Reject Guest-initiated `SK_PVP_HIT` `RaidFood` packets on Host (relying on Host-authoritative `h_HutTD` `:900`, or requiring a live `from` citizen within 12 m of `victim`'s main hut).
- Enforce `kRaidFoodFloor` before food deduction (or deduct the restored `kRaidFoodFloor - vf` difference from the raider's bundle/food so food is conserved).
- Enforce a per-player cumulative positive `FoodDelta` cap per editor visit (e.g. `<= 150` total per away interval / `<= 50` per 5 s window).

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (rivals_tribe, rivals_tribe_abilities_pets, rivals_tribe_wipe (20261210-200837), 0 faults).
- Unit tests in `tests/tribe_rivals_tests.cpp` (`LocalHint` round-trip, food conservation, away `FoodDelta` budget cap).
- SPORE-lab: `rivals_tribe` (3p gift basket Guest1->Guest2 and Guest1->Host, war food raid).

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
