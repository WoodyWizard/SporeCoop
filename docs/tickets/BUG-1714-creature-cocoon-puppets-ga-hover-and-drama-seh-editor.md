---
id: BUG-1714
title: "Creature Cocoon, Puppets & Drama: cocoon COM leak & newcomer trap, hold_pose/g_strays ABA, GA social hover ring, drama tuning SEH leak, and Rivals Editor flock block"
status: fixed
kind: bug
stage: Creature
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, Early Stages (Cell, Creature, Tribe), Wave 1 + Wave 2 Verified)
role: both
versions: 0.8.7.2
fixed_in: 0.8.7.3
branch: main
commits: 3ac8524b
tests: make test, creature_revive, rivals_creature, rivals_editor_drama
switch:
signature:
docs:
related: BUG-1651, BUG-1652, BUG-1674, BUG-1685, BUG-1699, BUG-1700
---

## Report
1. **[HIGH - SLOT TRAP / POSE LEAK] `CRE-20` (`mods/coop/cocoon.cpp:203-240, 321-325, 366-372, 430-444`, `mods/coop/puppets.cpp:156, 874-884`):**
   - `cocoon.cpp` has no `kPlayerLeave` hook. When a player leaves while `r.relook == true`, `despawn()` passes `keep_state = true` to `cocoon::puppet_gone()`, leaving `g_c[id]` alive with `c.puppet = nullptr`. A newcomer reusing slot `id` hits `cocoon::active(r.id) == true` (`puppets.cpp:953`), teleporting them to the departed player's old `c.spot`, shrinking them to `0.12f`, and trapping them in a cocoon for 6-15 s.
   - When Spore culls a cocooned puppet (`puppets.cpp:874-884`), line `:878` zeroes `r.puppet = nullptr` before `despawn(r)` (`:884`), so `cocoon::puppet_gone()` gets `nullptr` and never calls `game::hold_pose(old_puppet, false)`, leaving a stale raw pointer in `g_held_poses` (ABA freezes future creatures at that address).
   - `cocoon::wrap()` (`:217`) overwrites `c.puppet = p` without calling `game::hold_pose(old_c_puppet, false)` if `c.puppet != nullptr`.
2. **[MEDIUM - COM LEAK] `CRE-19` (`mods/coop/cocoon.cpp:282-294`, `mods/coop/session_glue.cpp:804-810, 875-883`):** On `kSessionEnd` in the same Creature world, `remotes_end()` -> `puppet_gone()` never stops/releases `g_once` (`kFxShell`/`kFxHatch` `IEffect*` COM refs) or any orphaned `g_c` entries. `cocoon::reset_all()` (`:289-290`) then calls `g_c.clear()` and `g_once.clear()` without `fx_end(f, true)`, leaking COM refs and leaving world VFX burning.
3. **[MEDIUM - GA HOVER RING] `CRE-31` (`mods/coop/puppets.cpp:304-309`):** `BUG-1685` added `scenario` (`modes::kScenario`) to `pass_enabled` (`:308`), but left `:309` as `bool social = g_social_hover_fix && creature;`. Partner captains in Galactic Adventures still show the green social hover ring and intercept clicks meant for adventure NPCs.
4. **[MEDIUM - ABA / DESTROY HAZARD] `CRE-32` (`mods/coop/puppets.cpp:197-199, 213-229`):** `forget_puppets()` records raw `r.puppet` into `g_strays` without `object_serial` and without a `SESSION_STATE` reset. `remove_strays()` can destroy a legitimate nestmate/baby allocated at a reused address in `avatar_herd()`.
5. **[MEDIUM - SEH UAF LEAK] `CRE-33` (`mods/coop/drama.cpp:410-429`, `drama::summon_for`):** Lends Host avatar's tuning pointer onto `puppet + 0xE84` (`tun = lent`), registering `&av` in `game::swap_open` (`:415`) but not `&tun`. A Win32 SEH fault inside `DramaManager_StartKind` permanently leaves Host's tuning pointer on `puppet + 0xE84` (UAF when Host evolves/reloads).
6. **[MEDIUM - COOLDOWN WASTE] `CRE-34` (`mods/coop/drama.cpp:214-222`, `mods/coop/player_rules.cpp:1427`):** When Host is in Creature Editor (`host_away() == true`), Host drops `K_FLOCK`, yet Guest's `h_Start` evaluates `evaluate_rivals_drama()` before checking `host_away()` (`:236`) and returns `BlockEvent` for `kind == 8`, wasting Guest's energy and Summon Flock cooldown with zero flock spawned.

## Root cause
Incomplete lifecycle/SEH guards across `cocoon.cpp`, `puppets.cpp`, and `drama.cpp`, plus missed `scenario` and `host_away()` conditions.

## Fix
- In `cocoon.cpp`: add a `kPlayerLeave` hook stopping `c.glow`, releasing `hold_pose`, and erasing `g_c[id]`; add a `kSessionEnd` `LIFECYCLE_HOOK(..., game_calls = true)` calling `fx_end(..., true)` on `g_c` and `g_once` before clearing; release `hold_pose` on old `c.puppet` inside `wrap()`.
- In `puppets.cpp`: force `keep_state = false` on leave/session-end; call `cocoon::puppet_gone()` before zeroing `r.puppet` at `:878`; change `:309` to `bool social = g_social_hover_fix && (creature || scenario);`; store `uint32_t serial = game::object_serial(r.puppet)` in `Stray`, verify it in `remove_strays()`, and clear `g_strays` on `kSessionEnd`.
- In `drama.cpp`: register `&tun` in `game::swap_open` alongside `&av` in `summon_for()`, and allow local `kind == 8` fallback when `host_away()` is true at `:215`.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (creature_revive, rivals_creature, rivals_editor_drama (20261210-200837), 0 faults).
- Unit tests in `tests/cocoon_tests.cpp`, `tests/creature_rivals_tests.cpp`, and `tests/puppets_tests.cpp`.
- SPORE-lab: `creature_cocoon`, `rivals_creature_editor`, `adventure`.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
