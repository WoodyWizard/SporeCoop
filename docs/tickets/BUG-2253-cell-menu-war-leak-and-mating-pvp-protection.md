---
id: BUG-2253
title: Menu War diplomacy leaks into Cell Together KO and networked PvP pierces Cell mating cutscene
status: fixed
kind: bug
stage: Cell, Menu
reported: 2026-12-31
source: YouTube playthrough audit (yZVymRQZivs)
role: both
versions: 0.8.16
fixed_in: 0.8.17
branch: fix-0817-cell
commits: 9cd23be9
tests: tests/cell_tests.cpp, tests/rivals_tests.cpp, tests/rivals_equivalence_tests.cpp
switch: cell.war_rivals_only
signature: "can_change_relations(true, Stage::None, false) == true; hurt_avatar bypasses +0x17C/+0x188"
docs:
related: BUG-1623, BUG-1685, BUG-1956
---

## Report
Two related Cell diplomacy and combat protection bugs were observed during the playthrough audit (W1A-08 and W1A-31):
1. With a Custom Rivals preset (e.g. Civ/Space Rivals while Cell is Together), the Host could declare War in the Galaxy Menu (`Stage::None`) before entering Cell Together; inside Cell Together, F9 hides diplomacy while the stale War relation remained stuck in memory and disqualified Symbiosis KO rescue helpers and respawn anchors.
2. Networked Cell PvP (`hurt_avatar` and `apply_rivals_pvp_damage`) bypassed native `DamageCell` checks and damaged or killed an avatar mid-mating or egg-laying cutscene (`+0x17C`, `+0x188`, animations `0x41`/`0x42`/`0x29`).

## Root cause
1. `rivals::can_change_relations` in `mods/coop/rivals_logic.h` allowed relation changes whenever `any_rivals` was true and `!valid_stage(cur_stage)` (`Stage::None`).
2. `nearest_partner` and `spawn_spot_named` in `mods/coop/cellsync.cpp` checked `rivals::at_war(...)` without gating on `rivals_active()`.
3. `cell_logic::can_take_player_hit` and `cellsync::avatar_can_take_hit` checked HP, `kInvuln`, `kDying`, `kDead`, and break states `+0x18C` but did not check mating/cinematic lock bytes `+0x17C`, `+0x188`, or mating/egg animations `+0x1B0` in `{0x41, 0x42, 0x29}`; `h_Break`, `chunk`, `h_DamageCell`, and `h_Swallow` likewise did not guard `avatar()` during mating locks.

## Fix
- Tightened `rivals::can_change_relations` in `mods/coop/rivals_logic.h` to require `any_rivals && valid_stage(cur_stage) && cur_stage_is_rivals`.
- Added `cell_logic::effective_cell_war`, `is_mating_anim`, `is_mating_or_cine_locked`, and extended `can_take_player_hit` in `mods/coop/cell_logic.h`.
- Registered `COOP_FIX("cell.war_rivals_only", "BUG-2253", ...)` in `mods/coop/cellsync.cpp`, guarded `nearest_partner` and `spawn_spot_named` with `rivals_active()`, and added `avatar_mating_locked` protection in `avatar_can_take_hit`, `h_DamageCell`, `chunk`, `h_Break`, and `h_Swallow` (`mods/coop/cellsync_combat.cpp`).
- Updated and extended unit tests in `tests/rivals_tests.cpp`, `tests/rivals_equivalence_tests.cpp`, and `tests/cell_tests.cpp`.

## Verification
- no-fail-run: live Wine lab run deferred to lead agent post-merge; unit tests verify OFF-path failure (`effective_cell_war(..., false)` leaks War into Together, `can_take_player_hit(..., false)` accepts hits during `+0x17C`/`+0x188`/`0x42`) and ON-path PASS.
- Unit PASS: `cell_tests`, `rivals_tests`, and `rivals_equivalence_tests` under ASan/UBSan (`make test`).

## History
- 2026-12-31: opened from playthrough audit (W1A-08, W1A-31).
- 2026-12-31: fixed in `9cd23be9` on branch `fix-0817-cell`.
- 2026-12-31: released in 0.8.17.
