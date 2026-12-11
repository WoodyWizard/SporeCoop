---
id: BUG-1721
title: "Tribe lifecycle & debug safety: permanent 64-tribe g_npc_tribes_made cap, missing world/session resets, and tribe_debug tool/member bounds"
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
related: BUG-1699
---

## Report
1. **[MEDIUM - PERMANENT MIRROR FAILURE / LIFECYCLE LEAKS] `TRIBE-15` (`mods/coop/tribe.cpp:496-497, 1560, 1693, 3409, 3714-3741, 3773, 4150, 6241, 6369`; `mods/coop/tribe_anims.cpp:64, 103`):**
   - `g_npc_tribes_made` (`tribe.cpp:3714, 3741`) is capped at `>= 64` and never reset on world change or session end. After 64 cumulative mirrored NPC tribes across sessions/reloads in one Spore process, Guests permanently stop mirroring new Host NPC villages.
   - `g_air_last` and unflushed `g_member_anim_out` (`tribe_anims.cpp:64, 103`) are never cleared on session end or world change.
   - `g_hold_seen`, `g_bt_frozen`, and `g_bt_freeze_at` are cleared only on `on_session_end`, not on `on_world_change` (raw `void*` ABA on reload).
   - `g_ours_c`, `g_ours_t`, `g_hand_repair`, `g_unmapped_since`, `g_conq_seen`, `g_stack_since`, and `g_grab_watch` hold raw pointers or world state and are never cleared on world change or session end.
2. **[LOW - DEBUG SAFETY] `TRIBE-20` (item 1) (`mods/coop/tribe_debug.cpp:1304, 1312, 1335, 1340`):** `party` command (`:1304`) iterates `F<void**>(pt, kToolsOff)` to `F<void**>(pt, kToolsOff + 4)` without an upper-bound sanity guard (`e - b < 256`, unlike `tribe_tools()`), and `party`/`act` debug loops (`:1312, :1335, :1340`) read `F<uint8_t>(c, kSelectedOff)` without checking `hm_ok(e_)`/`mirror_ok(e_)` liveness.

## Root cause
Tribe module globals omitted from `BUG-1699` lifecycle reset sweep, and debug helpers bypassing `tribe_tools()`/`hm_ok()` wrappers.

## Fix
- Reset `g_npc_tribes_made = 0` and clear all listed containers in a `LIFECYCLE_STATE(..., lifecycle::kSession | lifecycle::kWorld, ...)` hook (and `tribe_anims.cpp` reset).
- Use `tribe_tools(pt)` in `tribe_debug.cpp:1304` and guard `kSelectedOff` reads with `hm_ok(e_)`/`mirror_ok(e_)`.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (rivals_tribe, rivals_tribe_abilities_pets, rivals_tribe_wipe (20261210-200837), 0 faults).
- `coop.lifecycle held` checks across repeated Tribe reloads/sessions + unit tests in `tests/tribe_tests.cpp`.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
