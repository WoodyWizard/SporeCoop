---
id: BUG-1873
title: Tests: add binary-truth verification against SporeApp.exe and .package data to prevent tautological enum/table regressions
status: open
kind: test
stage: All
reported: 2026-12-17
source: Deep binary-truth & UX audit on v0.8.8.5 (9901af49)
role: both
versions: 0.8.8.5
fixed_in:
branch:
commits:
tests:
signature:
docs:
related:
---

## Report
Multiple swapped game ID/name mappings (BUG-1840 Dance/Charm, BUG-1865 0/13 Cell parts, BUG-1869 Space badges, BUG-1870 Static Bomb & Tribe fallback) slipped past unit and lab tests because tests asserted the same handwritten wrong constants.

## Root cause
Added tools/tests/binary_truth_check.py (wired into make test when Spore game files are present or via pinned binary-extracted ground-truth tables) and corrected misleading RE/code comments across tribe_logic.h, tribe.cpp, creature_rivals.cpp, creations.cpp, civ_rivals_logic.h, civ_rivals.cpp, civ.cpp, and history_logic.h.

## Fix
Planned for v0.8.8.6.

## Verification
Pending implementation and test runs.

## History
- 2026-12-17: filed from v0.8.8.5 binary-truth and UX deep audit.
