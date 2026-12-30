---
id: BUG-2242
title: Tribe Together party difficulty scales down synthetic hut destruction during away conquest
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-29
source: Live lab run 20261229-233037 (tribe_away_conquest)
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/coop-815-integration
commits: 3d87188b
tests: tests/tribe_tests.cpp, tribe_away_conquest
signature: "tribe: a hut falls here (health 400.0, attacker ...): state 1 under 135% party difficulty"
docs:
related: BUG-0777, BUG-0879, BUG-1492, BUG-2076
---

## Report
When a guest conquers an NPC village in Tribe Together while the host is away (main menu / editor / load) and the host returns to the world under default 2-player auto party difficulty (`135%`), the host's replay of the conquest fails to destroy the village's hut: the hut drops from `400` HP to `96.3` HP (`241/1000`, `state 1` instead of `state 2`), NPC villagers immediately repair it back up, and `realign` reverts the conquered village on the guest back to standing. Caught live in `out/lab/20261229-233037` (`tribe_away_conquest`).

## Root cause
- Commit `f04b42b1` (`BUG-2076`) added `scale_together_tribe_structure_damage()` to `h_HutTD` in `mods/coop/tribe_rivals.cpp` so `all.party_difficulty` (`135%` auto for 2 players, up to `300%`) scales Player -> NPC hut damage in Tribe Together.
- `fell_hut_by()` in `mods/coop/tribe.cpp` synthetically destroys a conquered village's hut by calling `hut->TakeDamage(hp + 10.f, ..., player_citizen)`.
- `h_HutTD` intercepted that synthetic lethal blow and divided `410.0` by `1.35` (`303.7`), leaving `400.0 - 303.7 = 96.3` HP (`241/1000`, `state 1`). In Tribe Rivals, `h_HutTD` would similarly apply protected-NPC 50% damage reduction to `fell_hut_by()`.

## Fix
- Added pure helper `tribe_logic::should_bypass_hut_damage_scaling(bool felling_hut)` in `mods/coop/tribe_logic.h`.
- Exported `tribe::is_felling_hut()` in `mods/coop/tribe.h` backed by a nested-safe `CALL_GUARD_DEPTH("tribe.felling_hut", g_felling_hut_depth)` around the synthetic `TakeDamage` vcall inside `fell_hut_by()` in `mods/coop/tribe.cpp`.
- Short-circuited `h_HutTD` in `mods/coop/tribe_rivals.cpp` directly to `o_HutTD` when `tribe_logic::should_bypass_hut_damage_scaling(tribe::is_felling_hut())` is true, leaving normal player combat damage scaling untouched.
- Added unit test `test_bug2242_synthetic_hut_fell_bypasses_party_difficulty()` in `tests/tribe_tests.cpp`.
- switch: none (unconditional guard on synthetic `fell_hut_by()` calls; `tribe.away_conquest` and `core.party_tuning` remain independent).

## Verification
- FAIL before fix: `out/lab/20261229-233037` (`tribe_away_conquest` FAIL: host logged `party difficulty: 135 % now` immediately before `a hut falls here (health 400.0, ...): state 1`, hut left at `241/1000` and repaired to `614/1000`).
- PASS unit check: `tests/tribe_tests.cpp` (ASan+UBSan).
- PASS live lab: `out/lab/20261229-235606` (`tribe_away_conquest` OK 87 s, host village conquered `state 2` and hut down `0/2` within 3 s of host return, 0 faults, 0 log gates).

## History
- 2026-12-29: opened from live lab run `20261229-233037` (`tribe_away_conquest`).
- 2026-12-29: fixed `h_HutTD` bypass in `3d87188b` and verified live in `out/lab/20261229-235606`.
- 2026-12-30: released in 0.8.16.
