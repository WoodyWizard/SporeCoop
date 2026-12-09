---
id: BUG-1700
title: "Thread Safety & SEH Hardening: Defer D3D/UTFWin calls out of Present (Space/Badges/Civ) and harden global guards in Tribe & SaveStrip"
status: fixed
kind: bug
stage: All
reported: 2026-12-09
source: Post-v0.8.7 Static Cluster Audit (Auditor 4 - Present/SEH safety cluster)
role: both
versions: 0.8.7
fixed_in: 0.8.7.1
branch: main
commits: 3dba71e9, 19b17ce0
tests: tests/core_tests.cpp, space, civ, tribe, rivals_civ, rivals_tribe
switch: none (post-v0.8.7 Present/SEH safety cluster fix)
signature:
docs:
related: BUG-1666, BUG-1668, BUG-1676
---

## Report
Static audit of `Present` (`SK_EV_FRAME`) call sites and Win32 SEH-protected hook scopes in v0.8.7 identified two safety clusters:
1. **[HIGH - HEAVY D3D/UTFWIN INSIDE `Present`] `mods/coop/spacecoop.cpp:3256, 3993-4245`, `mods/coop/space_badges.cpp:358`, `mods/coop/civ.cpp:1204, 3383, 3408`:** Heavy terrain/cutscene triggers, badge UI updates, and city wall/ornament rebuilds run synchronously inside `Present` (`SK_EV_FRAME`) instead of being deferred to the simulation thread via `coop::run_outside_frame`.
2. **[HIGH - SEH-UNSAFE GLOBAL GUARDS] `mods/coop/tribe.cpp:609-610, 777-867, 5023`, `mods/coop/savestrip.cpp:48-49, 286-316, 367-426`:** `g_spoof_player_tribe`, `g_bt_current_tribe`, `g_world_save_depth`, `g_world_save_hooks_ran`, and `avatar_herd_save_end()` are paired around native calls that can raise Win32 SEH exceptions (caught by outer handlers) without a `ScopedFlag` / SEH-safe cleanup or per-frame sanity reset, allowing the spoof or save-strip guard to stay stuck permanently for the rest of the session.

## Root cause
Direct invocation of simulation/UTFWin natives from `on_frame` and manual flag pair toggling without unwind/recovery guards.

## Fix
- Deferred heavy world/terrain/cutscene/combat/destroy ops (`spacecoop.cpp`), badge progress (`space_badges.cpp`), eco eradicate (`space_eco.cpp`), and Civ wall/ornament mutations (`civ.cpp`) out of `Present` via `H->run_outside_frame` using value/LiveRef captures and `world_epoch` / `stage_epoch` guards.
- Hardened `g_spoof_get_player_tribe`, `g_spoof_player_tribe`, and `g_bt_current_tribe` in `mods/coop/tribe.cpp` with RAII + `game::swap_open` lend-ledger `ScopedTribePtr` and a top-of-frame recovery reset in `tribe::tick`.
- Registered `g_world_save_depth`, `g_world_save_hooks_ran`, and `g_world_saving` in `mods/coop/savestrip.cpp` with `CALL_GUARD`/`CALL_GUARD_DEPTH`, wrapped `o_SaveGame` in RAII `WorldSaveScope`, and added top-of-frame recovery in `savestrip::tick()` ensuring `avatar_herd_save_end()` always restores compacted vectors.

## Verification
- no-fail-run: Present-thread and SEH unwind hardening verified via unit tests (`core_tests`, TSan/ASan, `ratchet_lint` 0 unregistered guards) and live SPORE-lab runs.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts).
- PASS: out/lab/20261209-161752 (18/18 PASS).

## History
- 2026-12-09: opened from post-v0.8.7 static cluster audit.
- 2026-12-09: fixed in `3dba71e9` and `19b17ce0` and verified via unit tests + SPORE-lab.
- 2026-12-09: released in 0.8.7.1.
