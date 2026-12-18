---
id: BUG-1873
title: Tests: add binary-truth verification against SporeApp.exe and .package data to prevent tautological enum/table regressions
status: fixed
kind: test
stage: All
reported: 2026-12-17
source: Deep binary-truth & UX audit on v0.8.8.5 (9901af49)
role: both
versions: 0.8.8.5
fixed_in: 0.8.8.6
branch:
commits: 3a2d1fd9
tests: make test
signature:
docs:
related:
---

## Report
Multiple swapped game ID/name mappings (BUG-1840 Dance/Charm, BUG-1865 0/13 Cell parts, BUG-1869 Space badges, BUG-1870 Static Bomb & Tribe fallback) slipped past unit and lab tests because tests asserted the same handwritten wrong constants.

## Root cause
Added tools/tests/binary_truth_check.py (wired into make test when Spore game files are present or via pinned binary-extracted ground-truth tables) and corrected misleading RE/code comments across tribe_logic.h, tribe.cpp, creature_rivals.cpp, creations.cpp, civ_rivals_logic.h, civ_rivals.cpp, civ.cpp, and history_logic.h.

## Fix
Added tools/tests/binary_truth_check.py validating Cell part slots (0x01483DD8), Creature social/ability IDs and magnitudes, Tribe ability/tool indices, Civ superweapon indices (0x01469290), Space BadgeManagerEvent IDs (0x00FE5440), and Adventure ability IDs against SporeApp.exe / pinned binary truth, wired it into Makefile unit-tools (make test), and corrected misleading RE/code comments across tribe, creature_rivals, creations, civ_rivals, civ, and history_logic.

## Verification
- no-fail-run: new test infrastructure preventing recurrence of BUG-1840, BUG-1865, BUG-1866, BUG-1869, BUG-1870, BUG-1871.
- PASS python3 tools/tests/binary_truth_check.py and PASS make test.

## History
- 2026-12-17: filed from v0.8.8.5 binary-truth and UX deep audit.
- 2026-12-17: fixed in 3a2d1fd9 and verified for 0.8.8.6.
