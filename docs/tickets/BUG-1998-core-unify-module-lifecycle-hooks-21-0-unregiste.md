---
id: BUG-1998
title: Core: unify module lifecycle hooks (21 -> 0 unregistered), remove duplicate clears, and add post-reset diagnostics
status: fixed
kind: bug
stage: All
reported: 2026-12-20
source: 0.8.9.1 architecture & stability audit (Stage 10)
role: host,guest
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: 0f4f0674
tests: tests/core_tests.cpp
signature:
docs:
related: BUG-1055, BUG-1533, BUG-1997
---

## Report
The 0.8.9.1 architecture audit highlighted three lifecycle-consistency hazards:
1. `ratchet_lint.py` still tracked 21 unregistered lifecycle functions (`cellsync`, `creations`, `find`, `npc`, `settings`, `shared`, `sreport`, `wsync`, `diag_stats`), bypassed by manual calls inside `session_glue.cpp`.
2. `mods/coop/tribe.cpp` cleared `g_cons_cd`, `g_guest_cons_cd`, `g_hold_seen`, `g_bt_frozen`, `g_bt_freeze_at`, `ff_clear_orders`, and `g_epic_stash` redundantly across `LIFECYCLE_STATE`, `on_session_end()`, and `on_world_change()`, and `LIFECYCLE_STATE("tribe.rivals_abilities_state")` called `game::destroy_instance()` directly inside a mod-state-only reset callback (violating `lifecycle.h` rules for `g_sess.update()` safety).
3. Neither `end_session()` nor `world_id_tick()` emitted a warning when registered state entries remained non-empty after a `kSession` or `kWorld` reset.

## Root cause
Incremental additions over earlier versions bypassed the central `LIFECYCLE_HOOK` registry and duplicated per-container clears across multiple reset entry points instead of relying on one canonical owner per state structure.

## Fix
- `mods/coop/lifecycle.h`: added structured `lifecycle::Residual` and `lifecycle::residual(Scope)` helper for programmatic post-reset leak checks.
- `mods/coop/tribe.cpp`: moved live game `game::destroy_instance(ref.p)` cleanup of trap proxies out of `LIFECYCLE_STATE("tribe.rivals_abilities_state")` into `on_session_end()` (preserving strict mod-state-only reset invariants), widened `tribe.epic_stash` to `kSession | kWorld`, and removed duplicate container clears already owned by `LIFECYCLE_STATE` entries.
- Registered `LIFECYCLE_HOOK` callbacks for `cellsync::on_player_leave`, `creations::on_player_leave`, `pfind::on_player_join`/`leave`, `npc::on_player_leave`, `settings::on_player_join`, `shared::on_player_leave`, `sreport::on_player_leave`, and `wsync::on_player_join`, moved their direct `session_glue.cpp` calls into the `!lifecycle::fire_player(g_fix_player_events, ...)` fallback path, and annotated the remaining intentionally direct/diagnostics entry points with `// lifecycle-exempt:`.
- `mods/coop/session_glue.cpp` and `mods/coop/coop.cpp`: added post-reset residual warnings whenever `lifecycle::left(kSession)` or `lifecycle::left(kWorld)` is non-empty after a reset.
- `tools/ratchet_baseline.json`: lowered `unregistered lifecycle functions` ratchet baseline from 21 to 0.

## Verification
no-fail-run: architecture refactor and static ratchet enforcement covered by unit tests and `ratchet_lint.py`
- `make -j$(nproc) all` compiled cleanly (`coop.dll`, `sporekit.dll`, `steam_api.dll`, `SporeCoopSetup.exe`).
- `tests/core_tests.cpp` added `test.residual_probe` verifying `lifecycle::residual(kSession)` detects leaked state after reset and returns clean once cleared.
- `make -j$(nproc) unit-cpp` passed all C++ test suites under ASan+UBSan; `python3 tools/ratchet_lint.py` reported `unregistered lifecycle functions 0 (baseline 0): 0 problem(s)`.

## History
- 2026-12-20: opened.
- 2026-12-21: fixed in 0f4f0674 (Stage 10 of 0.8.9.1 audit).
