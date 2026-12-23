---
id: BUG-2060
title: space: space_finale missing own_world check grants instant Space Rivals win / Staff of Life and space_rivals emigrated guest/chronicle/home bugs
status: fixed
kind: bug
stage: Space
reported: 2026-12-22
source: internal-audit-0.8.10
role: both
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: 49cc73c0
tests: make test
signature:
docs:
related:
---

## Report
space_finale.cpp lacked own_world::space_other() / peer_here() checks so joining from an endgame save instantly won Space Rivals (+50 Chronicle) or granted free Staff of Life in Together, and left incomplete kWorldChange/g_alone resets; space_rivals.cpp dropped all remote-sector guest Influence and +20 Chronicle alliances when Host had not lazily instantiated empire_of(npc_pol), lacked guest GD-41 validation, leaked g_chronicle_tracker across slot reuse, and reported/overwrote home stars before emigration finished.

## Root cause
Code inspection confirmed missing own_world guards in space_finale.cpp/space_ext.cpp, lazy mEmpires lookup in space_rivals.cpp, missing PLAYER_STATE clears for g_chronicle_tracker, and premature update_race_progress() home reports.

## Fix
Blocked space_ext/space_finale sends and receives when space_other() or !peer_in_session_space(from) and completed kWorldChange/g_alone reset; added wire-compatible guest NPC rel sync (op 5) + fail-closed GD-41/Protect enforcement; validated remote guest npc_pol without requiring host empire_of(); cleared g_chronicle_tracker in PLAYER_STATE; gated home star reporting on completed emigration and prevented clients from overwriting existing/other-player R7 homes.

## Verification
PASS: make test (space_rivals_tests, space_tests, ASan/UBSan).
no-fail-run: audit fix verified via unit tests.

## History
- 2026-12-22: opened and fixed in the pre-0.8.10 full codebase audit pass.
- 2026-12-22: released in 0.8.10.
