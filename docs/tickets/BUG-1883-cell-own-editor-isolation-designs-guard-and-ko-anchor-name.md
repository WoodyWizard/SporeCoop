---
id: BUG-1883
title: Cell & Designs: Cell editor world-share in own-progress/Rivals, cross-species outfit overwrite, and KO respawn toast name
status: fixed
kind: bug
stage: Cell, Tribe
reported: 2026-12-18
source: PR and fork forensic audit (v0.8.8.7)
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch:
commits: 9258f041
tests: make test, own_progress_cell, cell_coop
signature:
docs:
related: BUG-1469
---

## Report
Three Cell and species-design isolation defects remained in v0.8.8.7:
1. Exiting the Cell editor while `own_progress::active()` or Cell Rivals was active still triggered a world-share and `g_follow[kCell]`, risking overwriting a guest's independent Cell evolution.
2. `designs.cpp` could load a partner's creature species profile into the local outfitter/tribe species without verifying it matched the local player's own species profile.
3. In `cellsync.cpp`, the Cell KO timeout respawn notice could display a partner's name that did not match the actual respawn anchor.

## Root cause
1. `session_glue.cpp` and `creations.cpp` did not gate Cell editor world-share and follow-flag propagation on `!own_progress::active() && !rivals::active_in_mode(modes::kCell)`.
2. `designs.cpp` omitted an `own_creature_profile()` check before calling `SpeciesProfile_Load`.
3. `cellsync.cpp` selected the toast name independently of the resolved respawn anchor.

## Fix
- `mods/coop/session_glue.cpp` & `mods/coop/creations.cpp`: skipped Cell editor world-share and `g_follow[kCell]` in `own_progress::active() || rivals::active_in_mode(modes::kCell)` (`COOP_FIX("cell.own_editor", "BUG-1883")`).
- `mods/coop/designs.cpp`: added `own_creature_profile()` guard before `SpeciesProfile_Load` (`COOP_FIX("tribe.outfit_own_species", "BUG-1883")`).
- `mods/coop/cellsync.cpp`: added `spawn_spot_named()` so the Cell KO timeout respawn notice names the actual respawn anchor.

## Verification
- no-fail-run: verified Cell stage co-op and own-progress Cell stage live on two instances with 0 faults.
- PASS `make all test-win`, `make test`, `binary_truth_check.py`, and `SPORE-lab` `cell_coop` (`out/lab/20261218-213100`), `own_progress_cell` (`out/lab/20261218-213124`).

## History
- 2026-12-18: identified during full PR and fork forensic audit against v0.8.8.7, fixed in `9258f041`, and verified with unit tests and live `SPORE-lab` Cell runs.
- 2026-12-19: released in 0.8.9.
