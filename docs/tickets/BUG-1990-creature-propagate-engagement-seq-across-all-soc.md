---
id: BUG-1990
title: Creature: propagate engagement seq across all social messages and close pre-engage/meter edge cases
status: fixed
kind: bug
stage: Creature
reported: 2026-12-20
source: 0.8.9.1 architecture & stability audit (Stage 2)
role: host, guest
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: 6b4da9e7
tests: tests/npc_tests.cpp, make test
signature:
docs:
related: BUG-1984, BUG-1842, BUG-1859
---

## Report
`g_engage_seq` introduced in `BUG-1984` was only attached to `K_ENGAGE` and a subset of `K_RESULT` call sites; `fail_game()`, several `host_prompt_tick()` / `host_act()` branches defaulted `seq = 0`, and `K_PROMPT`, `K_PROGRESS`, `K_ACT`, and `K_CANCEL` did not carry `seq` at all. Under WAN latency, a stale failure or cancel from a superseded attempt on the same NPC could close or corrupt a newly started social attempt. Additionally, clicking a neutral wild from > 24 m or pressing HUD keys 1..4 from 16..24 m did not arm `K_PRE_ENGAGE`, and a transient `meter_ui() == nullptr` during `K_PROGRESS` lost `g_meter_frac`.

## Root cause
1. `send_result()` defaulted `uint16_t seq = 0`, allowing `fail_game()`, `host_prompt_tick()` (dead/host-socializing/damage/hostile), and `host_act()` rejection paths to transmit `seq = 0` (which bypassed `result_matches_engage_seq` legacy filtering).
2. `K_PROMPT`, `K_PROGRESS`, `K_ACT`, and `K_CANCEL` carried no sequence tag, so delayed messages from attempt N could race against attempt N+1 on the same NPC.
3. `h_PosseRelay` dropped clicks beyond 24 m without deferring `K_PRE_ENGAGE` until walk-in, `h_BarUse` skipped `send_pre_engage` at 16..24 m, and `K_PROGRESS` only updated `g_meter_frac` inside `meter_run()`.

## Fix
- `mods/coop/social_logic.h`: added `social_seq_matches()`, `prompt_matches_engage_seq()`, `progress_matches_engage_seq()`, `act_matches_game_seq()`, and `cancel_matches_game_seq()` (preserving `seq == 0` backward compatibility with legacy peers).
- `mods/coop/social.cpp`: removed default `seq = 0` from `send_result()`, `send_prompt()`, `send_progress()`, `fail_game()`, `send_cancel()`, and `send_act()`; passed exact `g.seq` / `eff_seq` / `g_engage_seq` on every path; appended optional backward-compatible trailing `u16 seq` on `K_PROMPT`, `K_PROGRESS`, `K_ACT`, and `K_CANCEL` and validated sequence matches on both Host and Guest.
- `mods/coop/social.h`, `mods/coop/social.cpp`, `mods/coop/npc.cpp`: added `remember_pre_engage_target()` for > 24 m clicks (firing `K_PRE_ENGAGE` once Guest walks into 24 m in `guest_tick`), called `send_pre_engage()` from `h_BarUse` at 16..24 m, and preserved `g_meter_frac` immediately on `K_PROGRESS` receipt before `meter_run()`.
- `tests/npc_tests.cpp`: expanded `test_social_logic()` to test rapid same-NPC re-engagement sequence filtering across `K_RESULT`, `K_PROMPT`, `K_PROGRESS`, `K_ACT`, and `K_CANCEL`, plus legacy `seq == 0` acceptance.

## Verification
- no-fail-run: sequence propagation gaps verified by static audit and locked with ASan/UBSan unit tests (`tests/npc_tests.cpp` `test_social_logic`).
- PASS `make -j$(nproc) all`, `make unit-cpp` (`npc_tests`, `social_tests`, `core_tests`, `sim_chaos_tests`), and `msg_manifest.py check`.
- PASS live lab `guest_befriend_creature` (`out/lab/20261220-201755`, 248 s, 0 faults).

## History
- 2026-12-20: opened from 0.8.9.1 stability audit (Stage 2), fixed in `6b4da9e7`, and verified with unit tests.
- 2026-12-22: released in 0.8.10.
