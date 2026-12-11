---
id: BUG-1748
title: "WSync & Designs: Oversized MSG_WSTATE Datagram Drop in Tribe/Civ, Non-Finite Wire Floats, Missing Session/World Resets, and Stale designs::g_save_swapped"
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
related: BUG-0612, BUG-1156, BUG-1157, BUG-1699, BUG-1702
---

## Report
Independent source verification confirmed 2 bugs in `mods/coop/wsync.cpp` and `mods/coop/designs.cpp`:
1. **[HIGH] `mods/coop/wsync.cpp:1576-1596, 1670-1695` vs `mods/coop/net/connection.cpp:113` (`CN-08`):** `wsync::host_tick()` packs every active row for the current stage into a SINGLE `net::Writer w` and calls `C.sess->send_unreliable_to(p.id, net::MSG_WSTATE, w)` (L1693). `Connection::send_unreliable()` drops any payload exceeding `1200 - 31 - 4 = 1,165` bytes (`unrel_too_big++`). Verified exact maximum payload sizes from `kRows` (`kMaxN = 48`, `kMarkerRows = 12`, `kMaxDesigns = 48`):
   - **Tribe stage:** header (6 B) + `tod` (23) + `day` (11) + `stages` (27) + `tribe_goal` (31) + `tribe_level` (11) + `tribe_outfit` (31) + `tribe_rel` (up to 243 B at 12 tribes) + `tribe_food` (up to 263 B) + `tribe_color` (up to 263 B) + `tribe_marker` (up to 339 B at 12 markers) = **1,248 B > 1,165 B** (already exceeds 1,165 B at 11 tribes + 12 markers: 1,188 B).
   - **Civ stage:** header (6 B) + `tod` (23) + `day` (11) + `stages` (27) + `civ_rel` (83) + `civ_money` (83) + `city_owner` (243 at 12 cities) + `civ_design` (up to 771 B at 48 designs) = **1,247 B > 1,165 B**.
   Worse, L1689 commits `g_host[i].sent = cur[i]` BEFORE `send_unreliable_to()` drops the oversized datagram, preventing non-continuous rows from retrying until the next full refresh (which also drops!).
2. **[MEDIUM] `mods/coop/wsync.cpp:209-215, 386, 485, 967-969, 1412-1416, 1488-1489, 1619-1627`, `mods/coop/designs.cpp:344-376` (`CN-21`):**
   - `s_tod` (L209-215), `s_nest` (L967-969), and `s_marker` (L1488-1489) reinterpret wire `uint32_t` values as `float` via `bitsf()` with NO `std::isfinite()` check. In `s_tod`, `1.f - dot <= 1e-4f` is `false` for `NaN`, writing `NaN` directly into `cTimeOfDay`; in `s_nest`, `nest_dist(mine, host) < kSameNest` is `false` for `NaN`, triggering spurious migration; in `s_marker`, `NaN`/`Inf` positions enter `MarkerJob` and native marker placement.
   - `wsync::on_session_end()` (L1619-1627) fails to reset `g_marker_jobs`, `g_marker_tries`, `g_marker_mine`, `g_marker_tab_was`, raw pointers `g_goal_target` / `g_gone_mission`, and `s_nest`'s `static double pending_since`; `wsync.cpp` also has no `kWorldChange` reset for these globals.
   - `designs::out_reset()` (`designs.cpp:369-376`, registered as `WORLD_STATE("designs.outfit")`) clears `g_out = Applied{}` without restoring/clearing `g_save_swapped = false`, risking a later `save_end()` writing stale `g_save_keep` from the previous world if `out_reset()` fired during an aborted save.

## Root cause
`wsync` assumed all active rows for a stage would always fit in one MTU datagram as new rows (`tribe_marker`, `tribe_color`, `civ_design`) were added over time, omitted `std::isfinite` on `bitsf()` decodes, and left auxiliary marker/goal/nest globals out of lifecycle cleanup.

## Fix
- In `wsync::host_tick()`, flush the current `MSG_WSTATE` `net::Writer` and start a new datagram whenever appending the next row would exceed `1150` bytes (well below `1165`), and only update `g_host[i].sent = cur[i]` for rows actually accepted by `send_unreliable_to()`.
- Add `std::isfinite()` validation on all floats decoded via `bitsf()` in `s_tod`, `s_day`, `s_nest`, and `s_marker` (rejecting non-finite entries before applying or queueing).
- Promote `s_nest`'s `pending_since` to file scope and clear `g_marker_jobs`, `g_marker_tries`, `g_marker_mine`, `g_marker_tab_was`, `g_goal_target`, `g_gone_mission`, and `g_nest_pending_since` in both `wsync::on_session_end()` and a `kWorldChange` hook.
- In `designs::out_reset()` (`designs.cpp:369`), call `if (g_save_swapped) save_end();` (or reset `g_save_swapped = false`) before clearing `g_out`.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (16/16 live SPORE-lab multi-stage suite (20261210-200837, 20261210-201856), 0 faults).
- Unit tests in `tests/core_tests.cpp` and `tests/fuzz_decoders.cpp`:
  1. Multi-datagram `MSG_WSTATE` splitting with full Tribe (12 tribes + 12 markers) and Civ (12 cities + 48 designs) tables, asserting every emitted datagram is `<= 1165` bytes and decoded identically on Guest.
  2. NaN/Inf `bitsf()` payloads in `s_tod`/`s_nest`/`s_marker` rejected cleanly; lifecycle reset test confirming zero stale globals.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
