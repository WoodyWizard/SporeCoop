---
id: BUG-1754
title: "Game Bridge Safety: CALL_GUARD_DEPTH for g_live_scope, readable() Guards in Herd/Avatar/Swap Paths, max_health Null Check, and Held-Pose/Air ABA Fixes"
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
related: BUG-0264, BUG-0426, BUG-0995, BUG-1067, BUG-1303, BUG-1699, BUG-1700
---

## Report
Source verification of `mods/coop/game.cpp` confirmed 5 lifetime, SEH, null-dereference, and pointer-ABA bugs:
1. **[HIGH - `GAME-01`] `g_live_scope` missing `CALL_GUARD_DEPTH` leaves `g_live` cache permanently enabled outside `LiveScope` after SEH unwind (`mods/coop/game.cpp:2836, 2886-2940`):**
   - `LiveScope()` / `~LiveScope()` manually increment/decrement `g_live_scope`, which is not registered via `CALL_GUARD_DEPTH` (unlike `g_idle_depth` at line 687).
   - Because `coop.dll` uses MinGW DWARF2 EH, any Win32 SEH unwind caught by Spore skips `~LiveScope()`, sticking `g_live_scope >= 1` permanently. `listed()` (`2886`) then never falls back to `scan_listed()` during game updates/world teardowns and directly dereferences `field<uint8_t>((void*)obj, 0x21)` (`2909`) without `skg::readable()`.
2. **[HIGH - `GAME-05`] `note_our_herd()` prunes stale cross-world herd pointers via raw `object_alive()`/`object_serial()` without `skg::readable()` (`mods/coop/game.cpp:201-215`):**
   - `g_our_herd_serial` (`201`) has no `LIFECYCLE_STATE` reset across world/session changes.
   - Once `g_our_herd_serial.size() > 1024` (`206`), line 208 evaluates `!object_alive(it->first) || object_serial(it->first) != it->second` without checking `skg::readable(it->first, 0x28)` (unlike `our_herd()` at line 214) or `listed(it->first, kHerdNoun)`, crashing on any decommitted herd address from a prior world.
3. **[MEDIUM - `GAME-06`] `game::max_health(nullptr)` guaranteed NULL-pointer dereference at `0x000005D4` (`mods/coop/game.cpp:1913-1917`):**
   - Line 1915 computes `float m = c ? skg::vcall<float>((uint8_t*)c + kCombatOff, 0x58 / 4) : 0.f;`, then line 1916 unconditionally falls through to `field<float>(c, kMaxHpOff)` when `m == 0.f`, reading `*(float*)(0x000005D4)` whenever `c == nullptr`.
4. **[MEDIUM - `GAME-07`] `creature_vtables_ok()` and `swap_guard_tick()` dereference freed/dangling pointers without `skg::readable()` (`mods/coop/game.cpp:1487-1488, 1744-1747`):**
   - `creature_vtables_ok(void* c)` (`1746`, called specifically to guard freed `mpAvatar` under `BUG-0264`) reads `*(void**)c` and `*(void**)((uint8_t*)c + kCombatOff)` without `skg::readable(c, kCombatOff + 4)`.
   - `swap_guard_tick()` (`1487-1488`) reads and writes `field<void*>(g_swap_puppet, 0xE84)` after an `o_NPCTickAI` SEH unwind without verifying `creature_listed(g_swap_puppet) && skg::readable(g_swap_puppet, 0xE88)`.
5. **[MEDIUM - `GAME-08`] `g_held_poses` missing `LIFECYCLE_STATE` and serial check (ABA animation freeze); `air_hold()` keeps stale serial on address reuse (`mods/coop/game.cpp:723-738, 2333-2345`):**
   - `g_held_poses` stores raw `void*` with no `LIFECYCLE_STATE(kSession | kWorld)` clear and no object serial check; any creature allocated at a freed cocooned puppet's address has `h_IdleRefresh` (`737`) permanently skipped.
   - `air_hold()` (`2338`) keeps `g_air[i].serial` unchanged when `on == true` updates an existing address slot; on heap reuse before eviction, the next `air_reassert()`/`air_culled_apply()` sees a serial mismatch and drops the valid hold.

## Root cause
Raw pointer caches and depth counters in `game.cpp` were not uniformly migrated to `CALL_GUARD_DEPTH`, `LIFECYCLE_STATE`, `skg::readable()`, and object-serial validation.

## Fix
1. Register `CALL_GUARD_DEPTH("game.live_scope", g_live_scope);` and set `g_live_dirty = true` whenever `callguard::reset()` resets a nonzero depth; add `skg::readable(obj, 0x28)` before line 2909 as defense in depth.
2. Clear `g_our_herd_serial` via `LIFECYCLE_STATE("game.our_herds", lifecycle::kWorld | lifecycle::kSession, ...)` and guard pruning at line 208 with `skg::readable(it->first, 0x28)` and `listed(it->first, kHerdNoun)`.
3. Return `0.f` immediately at the top of `max_health()` if `!c`.
4. Guard `creature_vtables_ok()` with `skg::readable(c, kCombatOff + 4)` and guard `g_swap_puppet` in `swap_guard_tick()` with `creature_listed(g_swap_puppet) && skg::readable(g_swap_puppet, 0xE88)`.
5. Store `{void* c, uint32_t serial}` in `g_held_poses`, register `LIFECYCLE_STATE("game.held_poses", lifecycle::kSession | lifecycle::kWorld, ...)`, and validate serial in `h_IdleRefresh`; refresh `serial = object_serial(c)` in `air_hold()` when `on == true`.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (16/16 live SPORE-lab multi-stage suite (20261210-200837, 20261210-201856), 0 faults).
- Add unit tests in `tests/core_tests.cpp` for `max_health(nullptr)`, `g_live_scope` reset via `callguard::reset()`, `g_held_poses` lifecycle reset, and `ratchet_lint` verification.
- Run `make -j$(nproc) all && make -j$(nproc) test` and Creature/Tribe lab suites (including multi-world reload and swap-guard tests).

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
