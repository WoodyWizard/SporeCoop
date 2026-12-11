---
id: BUG-1753
title: "GameFixes Safety: Bone Array End Bounds Check, skg::readable() Before Derefs, CALL_GUARD for g_in_sim_reset, and Swap Ledger Wrapping"
status: fixed
kind: crash
stage: All
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, UI, i18n, GameFixes, SporeKit, Loader & Updater, Wave 1 + Wave 2 Verified)
role: both
versions: 0.8.7.2
fixed_in: 0.8.7.3
branch: main
commits: 74d67ba3
tests: make test, rivals_cell, rivals_creature, rivals_tribe, rivals_civ, rivals_space, adventure_duo, adv_editor
switch:
signature:
docs:
related: BUG-0575, BUG-0584, BUG-1335, BUG-1427, BUG-1576, BUG-1610, BUG-1700
---

## Report
Verification of `mods/coop/gamefixes.cpp` (with `objdump` verification on `SporeApp.exe`) confirmed 4 crash and SEH-safety defects inside existing gamefix guards:
1. **[HIGH - `GAME-02`] `creature_bone_slot_ok()` (`BUG-1576`) omits bone array end check `[mdl + 0x2E8]`, permitting OOB heap dereferences (`mods/coop/gamefixes.cpp:2619-2643`; `SporeApp.exe` `0x00C11CB0`, `0x00C120B0`):**
   - `objdump` of `0x00C11CB0` (`GetBoneTransform`, `0xC11CE3..0xC11CFB`, `0xC11EB0..0xC11ECA`) and `0x00C120B0` (`AttachToBone`, `0xC12106..0xC12131`) confirms both index `[mdl + 0x2E4] + bone_idx * 0x2BC` with no bounds check against `[mdl + 0x2E8]` (`bones_end`, already established by `game.cpp:901-938` for `BUG-1335`).
   - `creature_bone_slot_ok()` checks only `bone_idx <= 4096` and `readable(slot, 0x20)`. When a model has fewer bones (e.g., 24) than `bone_idx` (e.g., 64), `bones + 64 * 0x2BC` often falls inside committed heap memory, passing `readable(slot, 0x20)`: `GetBoneTransform` reads arbitrary heap bytes as bone floats and `AttachToBone` (`0xC1211E`) loads `*(void**)slot` and reads `[bone_obj + 0x138..0x140]`.
2. **[HIGH - `GAME-03`] `heap_ptr()` unguarded dereferences inside `BUG-0575` model-effect guard and `BUG-0584` fruit-pool guard (`mods/coop/gamefixes.cpp:1495-1535, 1720-1738`):**
   - `heap_ptr(uintptr_t p)` (`1495`) checks only `p >= 0x10000 && p < 0xFFFE0000u && !(p & 3)` and never calls `skg::readable()`.
   - `vt_ok()` (`1502`), `model_fx_ok()` (`1514-1521`), `model_fx_scrub()` (`1529-1534`), and `fruit_vec_scrub()` (`1730`) directly dereference addresses validated only by `heap_ptr()`, crashing with an Access Violation inside the guard itself if a freed object's page was decommitted or holds an aligned unmapped address. Additionally, `vt_ok()` checks `in_image(vt)` without verifying `vt + (max(slot_a, slot_b) + 1) * 4 <= g_code_hi`.
3. **[HIGH - `GAME-04`, merges `C5-6` `g_in_sim_reset`] `g_in_sim_reset` lacks `CALL_GUARD` and `callguard::Hold`, permanently disabling stale-reference scrubbers after SEH unwind (`mods/coop/gamefixes.cpp:942, 952-974, 1003`):**
   - `sim_reset_guard()` sets `g_in_sim_reset = true` at line 959, calls `g_sim_reset_orig()` (`GalaxyMenu_SimReset`, a known SEH-fault site), and clears it at line 967 with no `CALL_GUARD` registration.
   - If a caught Win32 SEH fault unwinds past `sim_reset_guard()`, `g_in_sim_reset` stays `true` forever, causing `destroy_guard()` (`1003`) to evaluate `walk = creature && !(g_reset_walk_fix && g_in_sim_reset)` as `false` permanently, disabling `forget_sender`, `stale_attacker`, and `forget_last_attacker`.
4. **[LOW - `GAME-10`] `empire_update_color_guard()` and `spatial_bbox_guard()` mutate game fields around native calls without `game::swap_open` lend-ledger (`mods/coop/gamefixes.cpp:2339-2342, 2898-2900`):**
   - Temporary writes to `emp + 0xB0` (`mHomeStarID`) and `bytes[0x50]` (`~0x40u`) are restored manually after the native call; a caught SEH unwind skips restoration, permanently corrupting the object's state.

## Root cause
Earlier `gamefixes.cpp` hooks used lightweight range/manual guards predating `skg::readable()`, `[mdl + 0x2E8]` bone-end validation, `CALL_GUARD`, and `game::swap_open` lend-ledger patterns.

## Fix
1. In `creature_bone_slot_ok()`, read `bones_end = *(const uint8_t* const*)((const uint8_t*)mdl + 0x2E8)` and require `bones_end > bones`, `(bones_end - bones) % 0x2BCu == 0`, `(size_t)bone_idx < (size_t)(bones_end - bones) / 0x2BCu`, and `readable(slot, 0x2BC)`.
2. Guard all pointer dereferences in `vt_ok()`, `model_fx_ok()`, `model_fx_scrub()`, and `fruit_vec_scrub()` with `skg::readable(...)`, and check `vt + (max_slot + 1) * 4 <= g_code_hi` in `vt_ok()`.
3. Register `CALL_GUARD("gamefixes.in_sim_reset", g_in_sim_reset);` and hold it via `callguard::Hold reset_hold(g_in_sim_reset);` inside `sim_reset_guard()`.
4. Wrap temporary field mutations in `empire_update_color_guard()` and `spatial_bbox_guard()` with `game::swap_open` / `game::swap_close` (`swap_undo_u32` / `swap_undo_or32`) when `game::on_main()`.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (16/16 live SPORE-lab multi-stage suite (20261210-200837, 20261210-201856), 0 faults).
- Unit tests in `tests/core_tests.cpp` covering `bones_end` bounds validation, `vt_ok` upper-bound checks, and `ratchet_lint` confirming 0 unregistered guards.
- Live probes (`coop.bboxguard probe`, `coop.fxcut`) and `make -j$(nproc) all && make -j$(nproc) test` plus Creature/Civ/Space lab suites.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
