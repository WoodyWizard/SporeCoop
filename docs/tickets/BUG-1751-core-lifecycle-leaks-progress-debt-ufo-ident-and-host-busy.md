---
id: BUG-1751
title: "Core Lifecycle & Teardown Cleanup: Revive Debt World/Session Leak, modes::g_ufo_ident Leak, and host_busy Pause Stuck on Unload"
status: fixed
kind: bug
stage: All
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, Core, Netcode, World, Creations & Save-Strip, Wave 1 + Wave 2 Verified)
role: both
versions: 0.8.7.2
fixed_in: 0.8.7.3
branch: main
commits: 74d67ba3
tests: make test, rivals_cell, rivals_creature, rivals_tribe, rivals_civ, rivals_space, adventure_duo, adv_editor
switch:
signature:
docs:
related: BUG-0218, BUG-1472, BUG-1605, BUG-1682, BUG-1699
---

## Report
Independent source verification confirmed 3 core lifecycle/teardown state leaks:
1. **[MEDIUM] `mods/coop/own_progress.cpp:313-340, 374-386, 893-917` (`CN-25`):**
   - In `host_record()` (L313-318) and `host_own_record()` (L331-340), when a player switches to a different world, `r.world = world_now()` overwrites the stored world ID while leaving `r.debt` (Creature revive DNA debt) intact. Subsequent checks at L811 (`it->second.world == world_now() ? it->second.debt : 0.f`) then treat the old world's debt as belonging to the new world.
   - In `own_progress::on_session_end()` (L893-917), `g_recs` is never cleared and `g_store_serial` is never reset to `0`, so non-stable `"id:N"` records (and their `debt`) leak across hosted sessions into subsequent guests who receive the same slot ID.
2. **[MEDIUM] `mods/coop/modes.cpp:885, 926, 1036, 1088` (`C4-3`):** `static std::unordered_map<void*, UfoIdent> g_ufo_ident;` tracks spawned Space partner UFO puppets by raw `void*` pointer and is never cleared on `kWorldChange` or `kSessionEnd` (only erased individually in `space_despawn`/`space_alive`). Any puppet UFO freed natively during a galaxy/world reload or session end without going through `space_despawn` remains in `g_ufo_ident` indefinitely across multi-session runs.
3. **[LOW] `mods/coop/host_busy.cpp:269-275, 410`, `mods/coop/coop.cpp:2772` (`CN-29`):** `SESSION_STATE("core.host_busy")` (`host_busy.cpp:410`) resets `g_view`, `g_ann`, and `g_edge` without calling `hold(false, -1, ...)` or clearing `g_hold`. During a normal session leave, the next frame's `guest_tick()` (L270-271) releases the pause, but on mod unload (`coop.cpp:2772`) no further `guest_tick()` ever runs. Unloading `coop.dll` while a guest is held waiting on the host leaves `cGameTimeManager::Pause(kWaitReason)` or `modes::set_cell_hold(true)` permanently active.

## Root cause
Lifecycle reset callbacks in `own_progress.cpp`, `modes.cpp`, and `host_busy.cpp` omitted clearing `g_recs`/`g_store_serial`/`r.debt`, `g_ufo_ident`, and active `g_hold` pause state on world change, session end, or mod unload.

## Fix
- In `own_progress.cpp`: zero `r.debt = 0.f` whenever `r.world != 0 && r.world != world_now()` in `host_record()`, `host_own_record()`, and `charge_debt()`; clear `g_recs` and reset `g_store_serial = 0` in `own_progress::on_session_end()`.
- In `modes.cpp`: register a `LIFECYCLE_HOOK` (or `LIFECYCLE_STATE`) clearing `g_ufo_ident` on `lifecycle::kSessionEnd | lifecycle::kWorldChange`.
- In `host_busy.cpp:410` (`SESSION_STATE("core.host_busy")`): if `coop_core::g_hold != coop_core::Hold::None`, invoke `coop_core::hold(false, -1, "session end")` before resetting `g_view`/`g_ann`/`g_edge`.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (16/16 live SPORE-lab multi-stage suite (20261210-200837, 20261210-201856), 0 faults).
- Unit tests in `tests/core_tests.cpp` verifying `own_progress` debt resets on world change and `g_recs`/`g_store_serial` clear on session end, `modes` lifecycle hook clearing `g_ufo_ident`, and `host_busy` session-end release of `g_hold`.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
