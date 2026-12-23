---
id: BUG-2001
title: Cleanup: retire first batch of 35 obsolete COOP_FIX switches
status: fixed
kind: tooling
stage: All
reported: 2026-12-20
source: 0.8.9.1 architecture & stability audit (Stage 13)
role: host,guest
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: 6ce49f74
tests: tests/fixes_tests.cpp, make test
signature:
docs: docs/10-dev-pipeline.md#pipeline-fix-retire
related: BUG-1138
---

## Report
`python3 tools/fix_retire.py list` reported 1,050 registered `COOP_FIX` switches across the codebase, with 344 eligible retirement candidates that had shipped for multiple releases with recorded FAIL runs. Accumulating hundreds of single-use conditional legacy branches increases maintenance overhead and obscures control flow.

## Root cause
Historical `COOP_FIX` toggles from 0.7.10-0.7.16 remained in place after their fixes had stabilized across many releases and after their original regression tests and FAIL runs were archived.

## Fix
Retired the first safe batch of 35 verified single-use-site `COOP_FIX` switches across 21 files in `mods/coop/`, following `docs/10-dev-pipeline.md#pipeline-fix-retire`:
- Inlined the fixed (`true`) branch and removed the `static bool` and `COOP_FIX(...)` registration for: `cell.down_scale`, `cell.electric`, `cell.puppet_poison`, `cell.swallow_gone`, `cell.vote_mate`, `civ.away_ground`, `civ.boost_base`, `civ.build_refund`, `civ.capture_credit`, `civ.own_species_save`, `civ.space_build_hold`, `civ.space_planner_send`, `content.building_copy`, `core.arrival_nowait`, `core.evolve_notice`, `core.ui_give_fit`, `core.ui_other_world`, `core.uncapped_note`, `core.vote_guest_editor`, `creations.alias_own_world`, `creations.own_editor_no_replace`, `creations.species_retry`, `creations.swap_health`, `creature.puppet_scale`, `effects.ground`, `fields.zero_values`, `nest.mirror_epoch`, `npc.defer_identity`, `npc.epic_steps`, `npc.place_now_snap`, `npc.stale_last_attacker`, `parts.cell_apart`, `res.space_save`, `social.forget_leaver`, and `tribe.conquer_caption_guest`.
- Appended all 35 switches with their original ticket IDs, `fixed_in` versions, target retirement version `0.8.10`, and historical FAIL run IDs to `tools/fix_retired.txt` (221 -> 256 retired switches).
- Updated historical docstrings/comments across 30 `tools/tests/` files (including `suite.py`) to record each retired switch's historical failure without active `SPORE_FIX_OFF=` references, keeping all regression tests intact.
- Registered `COOP_FIX` count dropped from 1,050 to 1,015.

## Verification
no-fail-run: refactor / cleanup retiring already-verified legacy switches; every retired switch's original FAIL run is recorded in `tools/fix_retired.txt`.
- `make -j$(nproc) all`: clean build (`-Werror`).
- `fixes_tests`: 1,015 registrations, 985 fix bools defined, `fixes tests: ok`.
- `python3 tools/fix_retire.py check` and `python3 tools/fix_retire.py check --self-test`: 256 retired switches, 10 removed commands, `0 problem(s)`.
- `ratchet_lint.py`, `re_lint.py`, `static_guard_lint.py`: `0 problem(s)`.

## History
- 2026-12-20: opened.
- 2026-12-20: retired 35 single-use switches in `6ce49f74` and verified all linters and `fixes_tests`.
- 2026-12-22: released in 0.8.10.
