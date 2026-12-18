---
id: BUG-1865
title: Cell: Cell Rivals draft/toasts scramble all 13 part slots (0/13 match Spore), partner electric VFX invisible, and guests destroy shared part fragments
status: open
kind: bug
stage: Cell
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
Every Cell Rivals draft button and part pickup toast showed the wrong part name (e.g. Copy Electric unlocked Cilia, Copy Poison unlocked Spike, Copy Spike unlocked Electric); partner Electric charge glow and lightning bolts were invisible; guests with an already-unlocked part still destroyed shared part fragments in Cell Rivals.

## Root cause
(1) cell_rivals_logic.h:53-67 had 0/13 matches against SporeApp.exe table 0x01483DD8 (2=Jaw, 3=Filter Mouth, 4=Proboscis, 5=Poison, 6=Electric, 7=Spike, 8=Cilia, 9=Flagella, 10=Jet, 11=Eyes; 0,1,12 unused); (2) effects.cpp:576-592 (BUG-1266) blocked CellGfx_Update electric VFX while Cell_Step skips Cell_ElectricStep on partner puppets; (3) cellsync_combat.cpp:1176 (BUG-1822) only guarded is_host() on type-6 fragment interactions.

## Fix
Planned for v0.8.8.6.

## Verification
Pending implementation and test runs.

## History
- 2026-12-17: filed from v0.8.8.5 binary-truth and UX deep audit.
