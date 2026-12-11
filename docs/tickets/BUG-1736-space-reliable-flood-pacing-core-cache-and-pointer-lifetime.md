---
id: BUG-1736
title: "Space Pacing & Lifetime: join/escort reliable queue floods, space_finale g_core cross-save cache, fx_tools leak, g_released_ufos/Done::terrain/g_watch ABA & g_ufo_ident reset"
status: fixed
kind: bug
stage: Space
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, Late Stages (Civ, Space, Squadron, GA), Wave 1 + Wave 2 Verified)
role: both
versions: 0.8.7.2
fixed_in: 0.8.7.3
branch: main
commits: 3ac8524b
tests: make test, space_null_empire, rivals_space, space_rivals_rejoin_jump
switch:
signature:
docs:
related: BUG-1674, BUG-1695, BUG-1699, BUG-1704
---

## Report
Six verified Space reliable-queue flood, cross-save cache, refcount-leak, and raw-pointer ABA bugs:
1. **[HIGH - RELIABLE-QUEUE BURST FLOODS ON JOIN & EMPTY ESCORT HEARTBEAT (`BUG-1704` SIBLINGS)] `mods/coop/spacecoop.cpp:2605-2611, 4701-4705`, `mods/coop/space_eco.cpp:970-991`, `mods/coop/space_map.cpp:843-866, 972-997, 1979-1985`, `mods/coop/space_diplomacy.cpp:1122`, `mods/coop/squadron.cpp:1614-1653` (`SP-A15`, `C3-4`):**
   - Guest join triggers up to 3 synchronous unpaced `replay_star_species_to` bursts (up to 6,144+ reliable packets in ~2s) and 2 `replay_star_gen_to` bursts + all-peer `K_TERRA_REC`.
   - `space_eco.cpp:970-991` synchronously broadcasts up to 64 `K_ECO` packets to ALL peers on any join.
   - `space_map.cpp:1979-1985` clears all city hashes on `K_ROSTER_REQ`, flooding ALL peers with multi-chunk `K_KEPT_COLONY` blobs.
   - `squadron.cpp:1614-1653` sends reliable `K_ESCORT_STATE` every `0.15s` even when `escorts.empty()` (~60 reliable packets/sec in 4-player systems).
2. **[HIGH - `space_finale.cpp` `g_core` STALE ACROSS SAVE LOADS] `mods/coop/space_finale.cpp:80, 180-187, 735-745` (`SP-A14`):** `g_core` is never reset on `session_end()` or `kWorldChange` and cache hits never verify `F<int>(r, 0x48) == kStarCore` (1), locking Galactic Core finale logic onto a random non-core star after switching saves.
3. **[MEDIUM - `squadron.cpp` `on_world_change` LEAKS `g_fx_tools` REFCOUNTS] `mods/coop/squadron.cpp:58-70, 2022, 2042-2058` (`SP-A22`):** `on_world_change()` passes `false` to `clear_fx_tools(false)`, leaking up to 64 refcounted `cSpaceToolData` objects per world reload; `replay_player_fx` (`2052`) also omits `in_image(*(uintptr_t*)tool)`.
4. **[MEDIUM - `g_released_ufos` RAW `void*` ABA STRIPS LEGITIMATE SHIPS ON SAVE] `mods/coop/squadron.cpp:708-715, 1406` (`SP-A23`):** `g_released_ufos` stores raw `void*` and is pruned only during manual save; address reuse by new native UFOs causes `ufo_save_start` to strip legitimate native ships.
5. **[MEDIUM - `Done::terrain` & `g_watch` ABA, `g_pending_defended` MISSING `world_epoch`] `mods/coop/space_eco.cpp:114-118, 489, 678`, `mods/coop/space_allies.cpp:1725, 1780-1802, 2002-2019` (`SP-A27`):** `Done::terrain` compares raw `void* terrain` (leaving revisited planets visually bare on address reuse); `g_watch` keys by raw `void* mi`; `g_pending_defended` lacks `world_epoch`/`in_space` checks across save reloads.
6. **[MEDIUM - `modes.cpp` `g_ufo_ident` NEVER CLEARED ON WORLD/SESSION END] `mods/coop/modes.cpp:885, 926, 1036, 1088` (`C4-3`):** Uncleaned raw `void*` map accumulates stale puppet entries across galaxy/world reloads and sessions.

## Root cause
Unpaced synchronous join-replay hooks, reliable delivery for ephemeral telemetry, missing `world_epoch`/lifecycle resets, and raw pointer sets/maps without serials.

## Fix
- Consolidate `star_species`/`star_gen`/`K_TERRA_REC`/`K_ECO`/`K_KEPT_COLONY` rejoin replays into paced, unicast per-peer queues; suppress empty `K_ESCORT_STATE` after one clear and move escort pose updates to unreliable delivery.
- Validate `F<int>(r, 0x48) == kStarCore` + `world_epoch` in `space_finale::core_record()` and reset `g_core` on `session_end`/`kWorldChange`.
- Call `clear_fx_tools(true)` (with `in_image` check) on `on_world_change` and verify `tool_ok(tool)` in `replay_player_fx`.
- Key `g_released_ufos` by `object_serial` (pruning in `tick()`), clear `g_done[pid]` on planet leave, tag `g_pending_defended` with `world_epoch` + recheck `in_space()`/`world_epoch` in deferred lambda, and clear `g_ufo_ident` on `kSessionEnd | kWorldChange`.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (space_null_empire (20261210-200837); rivals_space, space_rivals_rejoin_jump (20261210-201856), 0 faults).
- Unit tests in `tests/space_tests.cpp`; `ratchet_lint` clean; live SPORE-lab `space` and 3-4p join/rejoin WAN soak checking reliable queue depth (`pending_to`).

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
