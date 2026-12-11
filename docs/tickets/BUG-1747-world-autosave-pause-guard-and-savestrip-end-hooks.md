---
id: BUG-1747
title: "World Save Safety: Autosave Missing BUG-1577 Pause/Modal Guard, Deferred savestrip::world_save(false) Restore, and SEH Unwind Skipping g_save_game_hooks"
status: fixed
kind: crash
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
related: BUG-1577, BUG-1675, BUG-1700, BUG-1735
---

## Report
Independent source verification confirmed 3 save-path corruption and unwind-safety bugs:
1. **[HIGH] `mods/coop/autosave.cpp:54, 98-105`, `mods/coop/world.cpp:897-961, 1110-1126, 2693`, `mods/coop/vote.cpp:797-820` (`CN-09`):** `BUG-1577` guarded `world::tick()` (`world.cpp:2693`) with `world::share_pause_block_reason()` to stop automatic saves from firing while the Pause Menu, Sporepedia, or the "Do you want to save?" Save & Exit modal dialog is open (which raced Save & Exit teardown and caused corrupt save slots and `0x00BA7FA7` `LoadGame` crashes). Verified that neither `autosave::tick()` (L98-105), `autosave::try_task()` (L54), `world::save_game()` (L897-961), nor `save_blocker()` (`vote.cpp:797-820`) checks `world::share_pause_block_reason()`. An autosave timer or stage milestone firing while the Save & Exit modal is open invokes `world::save_game()` directly, reproducing `BUG-1577`.
2. **[MEDIUM] `mods/coop/savestrip.cpp:285-339, 618-625` (`CN-19`):** `h_SaveGame()` enters `WorldSaveScope` -> `world_save(true)` -> `start_hooks()` (swapping Rivals `player_tribe()`/`player_civ()` back to Host, compacting `avatar_herd`, swapping `designs` keys, stripping guest designs). When `o_SaveGame()` returns, `WorldSaveScope` calls `world_save(false)`, which clears `g_world_saving = false` WITHOUT calling `g_save_hooks[i].second()` or `avatar_herd_save_end()`. Instead, hook restoration is deferred until `savestrip::tick()` on the NEXT frame (L618-625). For the remainder of the save frame, `g_save_game_hooks.second(wrote)`, `store::after_save()`, `world::on_host_save()`, Rivals perspective queries, UI, and `Herd_Update` all execute against the stripped/swapped Host-perspective state.
3. **[MEDIUM] `mods/coop/savestrip.cpp:313-339, 607-626`, `mods/coop/space_allies.cpp:1232-1339` (`C5-5`, scoped to `g_save_game_hooks`):** While `savestrip::tick()` (L613-623) DOES recover `g_save_hooks` (`civ_rivals::on_save_end`, `civ_own_designs::save_end`, etc.) on the next frame after an SEH unwind inside `o_SaveGame()`, `h_SaveGame()` invokes `g_save_game_hooks[i].first()` (`space_allies::save_game_before`, which unapplies landed mirrors into `g_landed_unapplied` or temporarily strips `g_landed_strip` UFO/culture/species keys) at L315-317 and only calls `g_save_game_hooks[i].second(wrote)` at L332-334 with NO RAII or next-frame recovery flag. If `o_SaveGame()` raises an SEH fault that unwinds past `h_SaveGame()`, `space_allies::save_game_after(false)` is never called, leaving `g_landed_unapplied` and `g_landed_strip` unrestored.

## Root cause
The `BUG-1577` pause/modal guard was placed at `world::tick()` rather than shared with `autosave` / `world::save_game()`; `savestrip::world_save(false)` retained pre-`BUG-1675` next-frame restore deferral; and `g_save_game_hooks` lacked a matching `g_save_game_hooks_ended` recovery latch in `savestrip::tick()`.

## Fix
- Check `world::share_pause_block_reason()` in `autosave::tick()` (L98-105), `autosave::try_task()` (L53), and `world::save_game()` (L910, or via `save_blocker()`) so no automatic or periodic save can fire while Pause Menu, Sporepedia, or an exit/modal dialog is active.
- In `savestrip::world_save(false)` (`savestrip.cpp:301-305`), synchronously invoke `end_hooks()` (running `g_save_hooks[i].second()`, `key_save_done()`, and `avatar_herd_save_end()` when `!g_hooks_ended`) immediately when `g_world_save_depth` drops to 0, keeping `savestrip::tick()` as the SEH-unwind fallback.
- Track `static bool g_save_game_hooks_ended = true;` around `g_save_game_hooks` in `h_SaveGame()`, and in `savestrip::tick()` invoke `for (auto& h : g_save_game_hooks) if (h.second) h.second(false);` if `!g_save_game_hooks_ended && !g_world_saving`.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (16/16 live SPORE-lab multi-stage suite (20261210-200837, 20261210-201856), 0 faults).
- Unit tests in `tests/core_tests.cpp` verifying `autosave` refusal under `share_pause_block_reason()`, synchronous `end_hooks()` ordering inside `world_save(false)` before `g_save_game_hooks.second()`, and `g_save_game_hooks` recovery in `savestrip::tick()`.
- Live SPORE-lab runs: `rivals_civ`, `rivals_tribe`, `space`, and autosave-while-paused regression check.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
