---
id: BUG-1865
title: Cell: Cell Rivals draft/toasts scramble all 13 part slots (0/13 match Spore), partner electric VFX invisible, and guests destroy shared part fragments
status: fixed
kind: bug
stage: Cell
reported: 2026-12-17
source: Deep binary-truth & UX audit on v0.8.8.5 (9901af49)
role: both
versions: 0.8.8.5
fixed_in: 0.8.8.6
branch:
commits: 3a2d1fd9
tests: make test, cell_attack_electric, rivals_cell
signature:
docs:
related:
---

## Report
Every Cell Rivals draft button and part pickup toast showed the wrong part name (e.g. Copy Electric unlocked Cilia, Copy Poison unlocked Spike, Copy Spike unlocked Electric); partner Electric charge glow and lightning bolts were invisible; guests with an already-unlocked part still destroyed shared part fragments in Cell Rivals.

## Root cause
(1) cell_rivals_logic.h:53-67 had 0/13 matches against SporeApp.exe table 0x01483DD8 (2=Jaw, 3=Filter Mouth, 4=Proboscis, 5=Poison, 6=Electric, 7=Spike, 8=Cilia, 9=Flagella, 10=Jet, 11=Eyes; 0,1,12 unused); (2) effects.cpp:576-592 (BUG-1266) blocked CellGfx_Update electric VFX while Cell_Step skips Cell_ElectricStep on partner puppets; (3) cellsync_combat.cpp:1176 (BUG-1822) only guarded is_host() on type-6 fragment interactions.

## Fix
Corrected all 13 Cell Rivals part slot definitions in mods/coop/cell_rivals_logic.h against SporeApp.exe table 0x01483DD8; synced native partner Electric charge glow and 21-point lightning bolts in mods/coop/effects.cpp (preserving BUG-1266 safety); and extended Cell Rivals type-6 fragment preservation in mods/coop/cellsync_combat.cpp to guests as well as host.

## Verification
- no-fail-run: verified 0/13 slot mismatch directly against SporeApp.exe 0x01483DD8 and verified via tools/tests/binary_truth_check.py on v0.8.8.5 (9901af49).
- PASS make test (incl. cell_rivals_tests and binary_truth_check.py) and PASS cell_attack_electric, rivals_cell in out/lab/20261217-214350.

## History
- 2026-12-17: filed from v0.8.8.5 binary-truth and UX deep audit.
- 2026-12-17: fixed in 3a2d1fd9 and verified for 0.8.8.6.
