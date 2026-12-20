---
id: BUG-1876
title: Galaxy Menu: null-this crash in cPlayer::GetConsequenceTrait when hovering a Sporepedia species card
status: fixed
kind: bug
stage: All
reported: 2026-12-18
source: PR and fork forensic audit (v0.8.8.7)
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch:
commits: 9258f041
tests: make test, binary_truth_check, menu_diag
signature:
docs:
related:
---

## Report
Hovering a species card inside the Galaxy Menu Sporepedia can invoke `cPlayer::GetConsequenceTrait` (`0x00C75880`) with `this == nullptr`, causing an immediate access violation before any game save is loaded.

## Root cause
`SporeCoop::cPlayer_GetConsequenceTrait` (`0x00C75880`, `__thiscall uint32_t(void*, uint32_t)`, `ret 4`) dereferences `this` unconditionally. In the Galaxy Menu before a save's `cPlayer` exists, UI tooltip queries can pass a null player pointer.

## Fix
- `mods/coop/gamefixes.cpp`: installed a MinHook guard on `SporeCoop::cPlayer_GetConsequenceTrait` (`COOP_FIX("game.trait_without_player", "BUG-1876")`) that checks `self != nullptr && skg::readable(self, 4)` and returns `0` cleanly when no `cPlayer` exists.

## Verification
- no-fail-run: verified binary signature of `0x00C75880` (`ret 4`, `thiscall`) on GOG 2024 `SporeApp.exe`; guard activates at startup and passes Galaxy Menu diagnostics with 0 faults.
- PASS `make all test-win`, `make test`, `binary_truth_check.py`, and `SPORE-lab` `menu_diag` (`out/lab/20261218-213100`).

## History
- 2026-12-18: identified during full PR and fork forensic audit against v0.8.8.7, fixed in `9258f041`, and verified with unit tests and live `SPORE-lab` runs.
- 2026-12-19: released in 0.8.9.
