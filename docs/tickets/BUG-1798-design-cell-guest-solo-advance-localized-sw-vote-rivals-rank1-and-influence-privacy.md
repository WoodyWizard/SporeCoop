---
id: BUG-1798
title: "Vote, Rivals Race & Privacy: Cell Guest advances alone when switch_vote=0 (DESIGN-05), Rivals Influence Protect/SmoothOver/TurnAgainst & timer privacy leaks (DESIGN-07), Civ SW vote editor-skip broken in non-English (DESIGN-08), #1 winner lost on disconnect (DESIGN-11)"
status: fixed
kind: bug
stage: All
reported: 2026-12-11
source: Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (4fa2cad9) (DESIGN-05, DESIGN-07, DESIGN-08, DESIGN-11)
role: both
versions: 0.8.7.4
fixed_in: unreleased
branch: main
commits: 2810c387, 32a8a87e
tests: make test, rivals_core, rivals_cell, rivals_civ, civ_sw_vote
switch:
signature:
docs:
related:
---

## Report
1. DESIGN-05 (`vote.cpp:1245,1426`): Cell Guest advances alone to Creature in Cell Rivals or when `core.switch_vote` is off.
2. DESIGN-07 (`rivals.cpp:923,2268`): `Protect`/`SmoothOver`/`TurnAgainst` broadcast to uninvolved rivals, and Rivals UI shows exact remaining protection seconds of enemy NPCs.
3. DESIGN-08 (`vote.cpp:1791`): Civ superweapon editor-skip checks English `'superweapon'` in localized `g_vote.text`, failing in RU/HU/ES/ZH.
4. DESIGN-11 (`rivals_logic.h:894-975`): `RaceState::clear_player` leaves `rank1_claimed = true` when #1 disconnects during catch-up, demoting remaining winner to #2.

## Root cause
Verified directly in SporeCoop HEAD `4fa2cad9` (`v0.8.7.4`) source, design specs (`docs/03-gameplay.md`, `docs/07-modes.md`, `docs/08-ui.md`, `docs/09-coop-design.md`, `docs/11-rivals.md`), GOG 2024 `SporeApp.exe` disassembly, and live `SPORE-lab` run `20261211-002953`.

## Fix
Always block Cell Guest local stage advance in `HostWorld::Same`; unicast `Protect`/`SmoothOver` to actor, restrict `TurnAgainst` to `(actor, rival_id)`, and hide non-ally protection countdowns; add explicit `bool skip_editors` flag to `Vote`; reset `rank1_claimed` (or promote #2) when #1 disconnects in `RaceState::clear_player`.

## Verification
- no-fail-run: code/unit-verified Cell Guest solo advance block, localized SW editor-skip, Rivals #1 disconnect promotion, and Influence privacy (`DESIGN-05,07,08,11`) covered in `tests/rivals_tests.cpp`.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab `rivals_civ` (`20261211-014940`), `rivals_core`, `rivals_cell`, `civ_sw_vote` (`20261211-015806`), 0 faults.

## History
- 2026-12-11: opened from Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (`4fa2cad9`).
- 2026-12-11: fixed (2810c387, 32a8a87e) and verified via full `make test` (10/10) and live SPORE-lab verification (37/37 passed, 0 faults).
