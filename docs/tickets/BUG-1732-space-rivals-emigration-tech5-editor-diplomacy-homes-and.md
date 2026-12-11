---
id: BUG-1732
title: "Space Rivals Integrity: emigration AddStarOwnership/tech5/0x100 ordering, Host-in-Editor 3-4p diplomacy clobber, OP_HOMES_SYNC pruning & NaN guard, spaceext::relation scoping"
status: fixed
kind: bug
stage: Space
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, Late Stages (Civ, Space, Squadron, GA), Wave 1 + Wave 2 Verified)
role: both
versions: 0.8.7.2
fixed_in: 0.8.7.3
branch: main
commits: 3ac8524b, 017e5ed4
tests: make test, space_null_empire, rivals_space, space_rivals_rejoin_jump
switch:
signature:
docs:
related: BUG-1555, BUG-1567, BUG-1680, BUG-1681, BUG-1703
---

## Report
Four verified Space Rivals state-integrity and transition bugs:
1. **[HIGH - EMIGRATION LEAVES HOME STAR TECH < 5, OMITS `0x100`, SKIPS `ConvertPlanetOwner`] `mods/coop/space_rivals.cpp:1767-1781` (`SP-A08`):** `apply_guest_emigration_task()` calls `a_AddStar(emp, new_star)` (`line 1768`) BEFORE promoting `new_rec` to tech 5 (`lines 1770-1771`). `objdump` (`0x00C34300..0x00C34440`) proves `AddStarOwnership` returns early if the star is already in `emp->mStars`, only calls `ConvertPlanetOwner` on tech-5 planets, and never sets `star+0x4C = 5` or `star+0x5C |= 0x100`. Thus `ConvertPlanetOwner` is skipped on the second call and the emigrated Guest's home star remains `mTechLevel < 5` without `kStarFlagColonized` (`0x100`).
2. **[HIGH - HOST-IN-EDITOR CLOBBERS 3-4p GUEST1<->GUEST2 DIPLOMACY] `mods/coop/space_rivalry.cpp:1104-1109, 1391-1440` (`SP-A09`):** When Host opens a Space Editor (`!in_space()`), `sync_from_rivals` returns early at `line 1393`, dropping Guest1<->Guest2 War/Ally transitions without updating `g_rel_names` or `g_rivals_sync_pending`. On Host's return to Space, `tick()` broadcasts stale `g_rel_names`, calling `clear_relations()` on Guests and resetting Guest1<->Guest2 to Neutral.
3. **[MEDIUM - `OP_HOMES_SYNC` NEVER PRUNES STALE HOMES & `sanitize_planet_city_poses` DISABLES NaN GUARD] `mods/coop/space_rivals.cpp:1080-1096, 2314-2337` (`SP-A26`):** `OP_HOMES_SYNC` merges into `g_homes` without clearing stale entries from prior saves/emigrations, permanently leaving old planets R7-protected. Line `1093` early-returns on `if (!g_city_orient_fix) return;`, making `sanitize_city_pose()`'s `BUG-1555` `(0,0,0)` NaN-crash fallback `else` branch dead code when the switch is toggled off.
4. **[MEDIUM - `spaceext::relation()` CHECKS RAW `!g_rivals`] `mods/coop/space_ext.cpp:167-174` (`SP-A28`):** `BUG-1680` scoped `spaceext::rivals()` to Space (`g_rivals && (mode == kSpace || space_open())`), but `relation()` directly below (`line 170`) still checks `if (!g_rivals || a == b)`, leaking sticky Rivals relations to non-Space callers.

## Root cause
Inverted native call order in Guest emigration, overly strict `!in_space()` drop in Host diplomacy sync, additive-only homeworld table sync, and missed `BUG-1680` sibling in `space_ext.cpp`.

## Fix
- Promote `new_rec` (`PlanetTech(5)`, `FillPlanet(5)`) BEFORE calling `a_AddStar` in `space_rivals.cpp`, and set `F<uint32_t>(new_star, 0x4C) = 5; F<uint32_t>(new_star, 0x5C) |= 0x105u;`.
- Allow `sync_from_rivals()` on Host to queue into `g_rivals_sync_pending` / update `g_rel_names` while `connected()` even when `!in_space()`, flushing before `host_broadcast()`.
- Rebuild `g_homes` cleanly on valid `OP_HOMES_SYNC`, and remove `if (!g_city_orient_fix) return;` at `space_rivals.cpp:1093`.
- Change `space_ext.cpp:170` to `if (!rivals() || a == b)`.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (space_null_empire (20261210-200837); rivals_space, space_rivals_rejoin_jump (20261210-201856), 0 faults).
- Unit tests in `tests/space_rivals_tests.cpp` for `g_homes` full-rebuild, `spaceext::relation` non-Space scoping, and Host-in-Editor relation preservation.
- Live SPORE-lab `rivals_space` run verifying Guest home star `mTechLevel == 5` & `0x100` flag and 3-player Editor diplomacy retention.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
