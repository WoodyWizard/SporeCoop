---
id: BUG-1681
title: "Host/Guest in Editor breaks Tribe/Civ/Space Rivals: dropped Draft picks, skipped Civ->Space transition, lost Space Core victory, free Influence exploit, and dropped K_PICK"
status: fixed
kind: bug
stage: All
reported: 2026-12-09
source: Cluster D expansion audit of tribe_rivals.cpp, civ_rivals.cpp, space_rivals.cpp, space_finale.cpp, shared.cpp, history.cpp
role: both
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: 9c095bb6, e8e76810, d6efb74c, 83de8e81, f9f4b22c
tests: rivals_history, rivals_tribe, rivals_civ, rp_rivals_planners, tests/history_rivals_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-1651, BUG-1649, BUG-1579
---

## Report
Direct Tribe, Civ, Space, and History siblings of `BUG-1651` (Creature Host-in-Editor):
1. **Tribe & Civ Rivals `active()` returns `false` while Host is in any Editor (`tribe_rivals.cpp:171, 1667, 1707, 1719, 1740`, `civ_rivals.cpp:324, 3097, 3138, 3150, 3192`, `shared.cpp:277-282`):** Guest Draft picks are consumed with 0 reward, catch-up race end skips Tribe Draft / softlocks Civ->Space `GameCiv_ShowPlanetWon`, Influence actions drop, and `shared::own_budget()` flips `false`.
2. **Space Rivals Galactic Core victory dropped while Host is in Editor or GA Adventure (`space_finale.cpp:451, 477`, `space_rivals.cpp:1997`):** `spacerivals::active()` returns `false`, so Host falls through to Together mode and drops `OP_CORE_ENTERED`, Chronicle points, and finale broadcast.
3. **Tribe & Civ Rivals faction messages dropped while Host is in Editor (`tribe_rivals.cpp:1985, 1998` `SK_GIFT`/`SK_PVP_HIT` RaidFood; `civ_rivals.cpp:3000-3060` `SK_GIFT`/`kSkDiploGift`/`kSkSpecPick`/`kSkDiploSpend`):** Zero away-queueing -> free diplomacy spend exploit on `kSkDiploSpend` and lost Guest->Guest gifts/specialty picks.
4. **Space Rivals `OP_CHARGE_MONEY` & `NPCREL_TURN_AGAINST`/`SMOOTH_OVER` dropped if target Guest is in Editor/GA (`space_rivals.cpp:2137-2167, 2205-2220`):** One-shot `run_outside_frame` sees `player_empire() == nullptr` -> free Influence exploit and wasted rival Influence.
5. **`history.cpp:670-677` silently drops Guest `K_PICK` starting philosophy card if Host is in Editor.**

## Root cause
- Stage Rivals callbacks gate on live `game::mode_id() == kStage` instead of stage intent (`active_in_mode` / `stage_rivals_wanted`) and lack away-operation queues across editor/GA visits.

## Fix
- Added `tribe_rivals::active_in_mode()` and Host-in-Editor away queues (`host_queue_away_op_ex()`, `host_drain_away_ops()` for gifts, RaidFood, NPC influence, draft picks, stage-race end) in `mods/coop/tribe_rivals.cpp` / `tribe_rivals.h` (`9c095bb6`), and `host_civ_rivals_away()` + `host_drain_away_ops()` (`g_away_*` queues for gifts, diplo gifts/spends, comm actions, spec picks, influence charges, draft picks, race end) in `mods/coop/civ_rivals.cpp` / `civ_rivals_logic.h` (`e8e76810`); kept `shared::own_budget()` active across editors (`mods/coop/shared.cpp`, `83de8e81`).
- Used `spacerivals::stage_rivals_wanted()` in `mods/coop/space_finale.cpp` and `mods/coop/space_rivals.cpp` so Host in Editor/GA records Space Rivals Core victory, and queued Guest-in-Editor `OP_CHARGE_MONEY` and `NPCREL_TURN_AGAINST`/`SMOOTH_OVER` shifts via `drain_away_ops_task()` in `mods/coop/space_rivals.cpp` (`d6efb74c`).
- Accepted Guest `K_PICK` starting philosophy card while Host is temporarily in an Editor in `mods/coop/history.cpp` (`83de8e81`).
- Verification scope: New C++ unit tests in `tests/civ_rivals_tests.cpp` (`e8e76810`: `should_queue_host_away`) and `tests/tribe_rivals_tests.cpp` (`ce416638`) + `make test` + broad live SPORE-lab PASS (`out/lab/20261209-144554` `rivals_history`, `rivals_tribe`; `145728` `rivals_civ`, `rp_rivals_planners`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-144554 (rivals_history, rivals_tribe), out/lab/20261209-145728 (rivals_civ, rp_rivals_planners).

## History
- 2026-12-09: opened from Cluster D Host-in-Editor expansion audit.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
