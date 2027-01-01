---
id: BUG-2255
title: Cell Editor-entry food loss window and raw food units mislabelled as DNA in meal toasts
status: fixed
kind: bug
stage: Cell, Editor
reported: 2026-12-31
source: YouTube playthrough audit (yZVymRQZivs)
role: both
versions: 0.8.16
fixed_in: 0.8.17
branch: fix-0817-cell
commits: 50410560
tests: tests/cell_tests.cpp, tests/core_tests.cpp, tests/validate_tests.cpp
switch: cell.editor_food_buf
signature: "refused away during Host Cell Editor entry; '+N food (DNA) from ... meals'"
docs:
related: BUG-0239, BUG-0351, BUG-1431
---

## Report
Two Cell shared-food UX and accuracy issues were observed during the playthrough audit (W1A-21 and W1A-14):
1. During the ~1-2 s window after Host enters the Cell Editor before Guest transitions to solo pool (`g_solo`), incoming `MSG_CELL_EAT` / `MSG_CELL_FOOD` meals were ACKed as `"refused away"` without being buffered, permanently dropping those bites.
2. Cell meal toasts formatted raw food progression points (`0..1000`, roughly 10-17 food per 1 DNA via `DNAForFood`) as `"+%d food (DNA) from %s's meals"`, making e.g. `+84 food` read as `+84 DNA` when only `+5 DNA` was gained.

## Root cause
1. `cellsync::on_message` in `mods/coop/cellsync.cpp` rejected all away `MSG_CELL_EAT` / `MSG_CELL_FOOD` packets even when Host was specifically in `kEditor` / `kEdit` during an active Cell session.
2. `dna_ledger::Part` in `mods/coop/dna_ledger.h` had no `dna_delta` field and `dna_ledger::notice_text` hard-coded `"+%d food (DNA) from ... meals"` for `Cause::Meal`; `ACT_SHRINK` and `ACT_GONE` in `mods/coop/cellsync.cpp` also skipped `C.food_cause`.

## Fix
- Added bounded `cell_logic::EditorFoodBuf` (cap 64) and `should_buffer_editor_food` in `mods/coop/cell_logic.h`.
- Registered `COOP_FIX("cell.editor_food_buf", "BUG-2255", ...)` and `LIFECYCLE_STATE("cell.editor_food_buf", lifecycle::kSession | lifecycle::kWorld, ...)` in `mods/coop/cellsync.cpp`: buffers incoming guest meals while Host is in `kEditor`/`kEdit` during an active Cell session (preserving `coop.pool away 1` behavior for `BUG-0239`), drops stale entries on stage/world exit or player departure, and applies + ACKs them via `food_in_step` (`o_AddFood`) upon returning to `in_cell()`.
- Added `C.food_cause` reporting to `ACT_SHRINK` and `ACT_GONE` and exported `cellsync::dna_delta_for_food(before, after)` in `mods/coop/cellsync.h` / `mods/coop/cellsync.cpp`.
- Extended `dna_ledger::Part` with `int dna_delta = -1` and `Notices::add` accumulation in `mods/coop/dna_ledger.h`, updating `notice_text` to format `"+%d food (+%d DNA) from ... meals"` when `dna_delta > 0` and `"+%d food from ... meals"` otherwise (never mislabelling raw food as `(DNA)`).
- Added unit tests in `tests/cell_tests.cpp`, `tests/core_tests.cpp`, and updated `tests/validate_tests.cpp`.

## Verification
- no-fail-run: live Wine lab run deferred to lead agent post-merge; unit tests verify OFF-path failure (`should_buffer_editor_food(false, ...)` refuses buffering) and ON-path PASS for buffering, lifecycle drops, and meal toast formatting.
- Unit PASS: `cell_tests`, `core_tests`, `validate_tests`, and `i18n_audit_check.py --verify` (`make test`).

## History
- 2026-12-31: opened from playthrough audit (W1A-21, W1A-14).
- 2026-12-31: fixed in `50410560` on branch `fix-0817-cell`.
- 2026-12-31: released in 0.8.17.
