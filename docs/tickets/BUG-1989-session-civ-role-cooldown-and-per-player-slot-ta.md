---
id: BUG-1989
title: Session: Civ role cooldown and per-player slot tables leak across player ID reuse and lack host role confirmation
status: fixed
kind: bug
stage: All
reported: 2026-12-20
source: 0.8.9.1 architecture & stability audit (Stage 1)
role: host, guest
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: b1e1c6b6
tests: tests/core_tests.cpp, tests/net_tests.cpp, make test
signature:
docs:
related: BUG-0064, BUG-0422, BUG-1817
---

## Report
When a player picks a Civilization governor role (e.g. military) on slot ID 1, disconnects, and a different newcomer connects 10 seconds later and receives reused slot ID 1, the host rejects the newcomer's economic role pick with ~110 s of leftover cooldown while the guest UI stays desynchronized showing economic. An audit of all `uint8_t`-keyed maps across `mods/coop/` also identified 8 additional per-slot tables (`world.cpp`, `history.cpp`, `diag_sync.cpp`, `space_eco.cpp`, `spacecoop.cpp`, `space_rivalry.cpp`, `squadron.cpp`, `tribe.cpp`) not registered in `PLAYER_STATE`.

## Root cause
1. `g_role_cd` in `mods/coop/session_glue.cpp` was keyed solely by temporary `uint8_t` slot ID and never registered in `PLAYER_STATE` or erased in `player_leave`, whereas `g_roles` was erased.
2. In `Route::Lobby` (`mods/coop/session_glue.cpp:1545`), clients blindly overwrote the host's authoritative `e.role` with their local optimistic `my_role`, so a host rejection left client and host permanently out of sync.
3. Eight other `uint8_t`-keyed maps (`g_share_asked`, `g_sent`/`g_sent_at`, `g_mark_last`, `g_partner_star`/`g_partner_synced_planet`/`g_resend_q`, `g_terra_partner_star`, `g_own_emp_hit_at`, `g_pending_escorts`, `g_epic_player_dmg`) were omitted from `PLAYER_STATE`.

## Fix
- `mods/coop/role_logic.h`: added `RoleTracker` (unifying slot role + cooldown in `PlayerRoleSlot`, separating temporary slot IDs from stable `Session::player_key()`, allowing returning players to reclaim their pre-disconnect role while enforcing the 120 s switch cooldown, and giving newcomers on reused slot IDs a clean slate) and `ClientRoleSync` (reconciling optimistic guest picks against host `role_ack` confirmation or legacy timeout).
- `mods/coop/net/lobby.h`: added optional backward-compatible trailing `n x u16 role_ack` to `write_lobby`/`read_lobby`.
- `mods/coop/session_glue.cpp`: replaced `g_role_cd` with `RoleTracker` registered via `PLAYER_STATE("session.roles", ...)`, wired `on_join`/`on_leave` with `g_sess.player_key()`, appended optional trailing `u16 req_seq` on `MSG_ROLE`, broadcast confirmed notices from Host, and reconciled `Route::Lobby` on guests via `ClientRoleSync` (rolling back rejected picks and cooldowns cleanly).
- Registered the 8 remaining per-slot maps in `PLAYER_STATE` across `world.cpp`, `history.cpp`, `diag_sync.cpp`, `space_eco.cpp`, `spacecoop.cpp`, `space_rivalry.cpp`, `squadron.cpp`, and `tribe.cpp` (migrating departed players' epic damage credit to retired synthetic IDs so newcomers never inherit slot credit).
- `tests/core_tests.cpp`, `tests/net_tests.cpp`: added unit tests covering slot reuse by a newcomer, returning player cooldown persistence, host rejection rollback, legacy host compatibility, and `write_lobby`/`read_lobby` `role_ack` round-trip.

## Verification
- no-fail-run: reproduced in isolated simulation and locked with unit tests under ASan/UBSan (`tests/core_tests.cpp` `role_logic` suite and `tests/net_tests.cpp` `lobby roles` suite).
- PASS `make -j$(nproc) all`, `make unit-cpp unit-net` (including ASan/UBSan `core_tests`, 8-shard `net_tests`, `fakepeer_check`, `sim_chaos_tests`), `msg_manifest.py check`, `labimpact.py --check`, `ratchet_lint.py`.
- PASS live lab `civ_shared` (`out/lab/20261220-201755`, 55 s, 0 faults).

## History
- 2026-12-20: opened from 0.8.9.1 stability audit (Stage 1), fixed in `b1e1c6b6`, and verified with unit tests.
- 2026-12-22: released in 0.8.10.
