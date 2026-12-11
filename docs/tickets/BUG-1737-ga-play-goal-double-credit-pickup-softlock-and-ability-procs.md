---
id: BUG-1737
title: "GA Play Goals & Abilities: double/triple Befriend/Ally/Charm/Dismiss crediting, rapid multi-item pickup softlock & single-step credit, CreatureAbilityHit result/proc/AllyHeal bugs"
status: fixed
kind: bug
stage: Adventure
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, Late Stages (Civ, Space, Squadron, GA), Wave 1 + Wave 2 Verified)
role: both
versions: 0.8.7.2
fixed_in: 0.8.7.3
branch: main
commits: 3ac8524b
tests: make test, adventure_duo, adv_editor
switch:
signature:
docs:
related: BUG-1653, BUG-1670, BUG-1696
---

## Report
Three verified (`objdump` + source) Galactic Adventures Play goal-counting and captain-ability bugs:
1. **[HIGH - DOUBLE/TRIPLE GOAL CREDITING & UNCREDITING] `mods/coop/adventure.cpp:1588-1651, 2259-2276, 2300-2326` (`GA-01`):** `objdump` proves `cPosseSimulator_AddMember` (`0x00D544C5`) already calls `ScenarioPlay_OnAlly` (`0x00F1D3E0` -> `ScenarioCreditGoal`), `CreatureSocialSuccess` (`0x00D9BDA1`) already calls `ScenarioPlay_OnBefriend` (`0x00F1D310` -> `ScenarioCreditGoal`), and `ScenarioPlay_OnLoseAlly` (`0x00F1B4BD`) calls `ScenarioPlay_UncreditGoal`. `apply_ability_fx_native` holds `g_in_ability_mirror` but NOT `g_adv_applying`, AND calls BOTH `o_PosseAddMember` AND explicit `a_OnAlly` on `AB_POSSE_RECRUIT`/`AB_CHARM`. Recruiting 1 ally credits 3/3 on Leader (and echoes extra `+1` proposals from Followers in 2-4p); `AB_SOCIAL_SUCCESS` and `AB_POSSE_DISMISS` likewise double-credit/uncredit.
2. **[HIGH - FOLLOWER RAPID MULTI-ITEM PICKUP SOFTLOCK & SINGLE-STEP CREDIT] `mods/coop/adventure.cpp:874-888, 1205-1224` (`GA-11`):** Collecting 2 items within `0.75s` on a Follower before Leader's `K_COMMIT` returns computes identical `gd.count = cur_count + 1`, hits `dup == true` (`1207-1208`), and drops the second `K_PROPOSE_DELTA(+1)` while both items are destroyed -> permanent 4/5 softlock. Additionally, `apply_goal_credit_native` (`886`) calls `o_CreditGoal` only once even when `gd.count - have > 1` (unlike `apply_goal_uncredit_native` looping up to 16 steps).
3. **[HIGH - `h_CreatureAbilityHit` IGNORES RESULT/PROC PROBABILITY & MULTI-EMITS `AB_ALLY_HEAL`] `mods/coop/adventure.cpp:1478-1585` (`GA-08`):** `objdump` (`0x00C20BB0..0x00C20C03`, `0x00C21173`) proves `CreatureAbilityHit` returns `bool` in `AL` and gates every effect in `ab+0xB8..0xBC` by probability `ab+0xCC[i]` and immunity. `h_CreatureAbilityHit` never checks `if (!res) return res;` and never checks `ab+0xCC[i]`, broadcasting Stun/Poison/Charm/Fear on missed/immune/unprocced hits. For AoE Ally Heal (`0x1D`), Spore invokes `CreatureAbilityHit` once per healed ally, emitting `AB_ALLY_HEAL` `N` times per cast (4x heal with 3 posse members).

## Root cause
Missing `g_adv_applying` hold + redundant `a_OnAlly` call in `BUG-1670`, overly coarse `(act, slot, count)` dedup on Follower pickups, single-step credit apply, and missing hit-result/proc-check/cast-throttle in `h_CreatureAbilityHit`.

## Fix
- Hold `callguard::Hold applying(g_adv_applying);` for `AB_CHARM`, `AB_SOCIAL_SUCCESS`, `AB_POSSE_RECRUIT`, and `AB_POSSE_DISMISS` in `apply_ability_fx_native`, and remove the redundant explicit `a_OnAlly` when `o_PosseAddMember` already succeeded.
- Dedup Follower `K_PROPOSE_DELTA` by `(goal, spatial1)` within the same tick instead of suppressing distinct items for `0.75s`; loop `o_CreditGoal` up to `std::min(gd.count - have, 16)` in `apply_goal_credit_native`.
- Return early when `!res` in `h_CreatureAbilityHit`, gate effect emission on `ab+0xCC[i] > 0.f` (and target state change for Stun/Poison), and debounce `AB_ALLY_HEAL` (~0.25s per cast).

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (adventure_duo (20261210-200837); adv_editor (20261210-201856), 0 faults).
- Unit tests in `tests/adventure_tests.cpp` covering multi-step credit and rapid multi-item proposals.
- Live SPORE-lab GA play run testing Collect 5, Ally/Befriend goals, and captain abilities.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
