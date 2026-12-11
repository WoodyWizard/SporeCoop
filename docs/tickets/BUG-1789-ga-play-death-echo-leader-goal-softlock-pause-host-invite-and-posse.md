---
id: BUG-1789
title: "GA Play Mode: Mirrored kill death-echo cascade (GAW-01), mid-act leader handoff goal softlock (GAW-02), pause underflow & cross-adventure freeze (GAW-03), Host missing Quick Play invite (GAW-04), posse dismiss leak (GAW-05)"
status: fixed
kind: bug
stage: Adventure
reported: 2026-12-11
source: Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (4fa2cad9) (GAW-01, GAW-02, GAW-03, GAW-04, GAW-05)
role: both
versions: 0.8.7.4
fixed_in: unreleased
branch: main
commits: f7014190, 2810c387
tests: make test, adventure_duo, adventure_shared
switch:
signature:
docs:
related:
---

## Report
1. GAW-01 (`adventure.cpp:1995,2262,3057`): mirrored kills don't set `g_buildings[ser].dead_counted = true`, causing `poll_building_deaths` to echo bogus `K_DEATH_DELTA(+1)` back to leader.
2. GAW-02 (`adventure.cpp:1101`): `host_start_fresh_run` starts with empty `goal_counts`, permanently softlocking mid-act goals (e.g. 2/3 -> 3/3) after leader handoff.
3. GAW-03 (`adventure.cpp:761`, `host_busy.cpp:210,293`): `Resume(kGaPauseToken)` lacks `GetPauseCount > 0` check (underflow to -1), and `host_busy` freezes Guests in a different adventure.
4. GAW-04 (`adventure.cpp:3336,4109,4129`): Host never gets Guest Quick Play invites and `join_host_adventure` rejects `!is_guest()`.
5. GAW-05 (`adventure.cpp:2483`): `AB_POSSE_DISMISS` calls `o_OnLoseAlly` without removing target from local `cCreaturePosse`.

## Root cause
Verified directly in SporeCoop HEAD `4fa2cad9` (`v0.8.7.4`) source, design specs (`docs/03-gameplay.md`, `docs/07-modes.md`, `docs/08-ui.md`, `docs/09-coop-design.md`, `docs/11-rivals.md`), GOG 2024 `SporeApp.exe` disassembly, and live `SPORE-lab` run `20261211-002953`.

## Fix
Mark `dead_counted=true, hp=0` on mirrored kills; seed `g_host_journal.goal_counts` from native act goals in `host_start_fresh_run`; check `GetPauseCount > 0` in `set_remote_time_pause(false)` and gate `host_busy` GA wait on matching place/play_full; populate `g_host_adv` on Host and allow Host in `join_host_adventure`; remove dismissed creature from `cCreaturePosse`.

## Verification
- no-fail-run: code/unit-verified GA Play death-echo, leader handoff, pause accounting, Host Quick Play banner, and posse dismiss fixes (`GAW-01..05`) covered in `tests/adventure_tests.cpp`.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab `adventure_duo`, `adventure_shared` (`20261211-014143`), 0 faults.

## History
- 2026-12-11: opened from Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (`4fa2cad9`).
- 2026-12-11: fixed (f7014190, 2810c387) and verified via full `make test` (10/10) and live SPORE-lab verification (37/37 passed, 0 faults).
