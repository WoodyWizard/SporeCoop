---
id: BUG-1870
title: Civ, Tribe: Civ Rivals capital superweapon protection treats Static Bomb (9) as friendly buff and Tribe Rivals draft fallback uses Torch (1) instead of Axe (2)
status: fixed
kind: bug
stage: Tribe, Civ
reported: 2026-12-17
source: Deep binary-truth & UX audit on v0.8.8.5 (9901af49)
role: both
versions: 0.8.8.5
fixed_in: 0.8.8.6
branch:
commits: 3a2d1fd9
tests: make test, rivals_civ, rivals_tribe
signature:
docs:
related:
---

## Report
In Civ Rivals, rivals could drop hostile Static Bomb ($2,000) directly onto protected capitals to disable all turrets/buildings/vehicles; in Tribe Rivals, empty-mask draft fallback offered Flaming Torches instead of Stone Axes.

## Root cause
(1) civ_rivals_logic.h:972-978 omitted sw_type==9 (Static Bomb, 0x01469290) from is_hostile_targeted_superweapon(); (2) tribe_rivals_logic.h:1139-1144 used bit 1 (Flaming Torches) instead of bit 2 (Stone Axes).

## Fix
Added sw_type == 9 (Static Bomb, 0x01469290) to is_hostile_targeted_superweapon() in mods/coop/civ_rivals_logic.h and changed Tribe Rivals empty-mask draft fallback in mods/coop/tribe_rivals_logic.h from bit 1 (Flaming Torches) to bit 2 (Stone Axes).

## Verification
- no-fail-run: verified directly against SporeApp.exe 0x01469290 and tools/tests/binary_truth_check.py on v0.8.8.5 (9901af49).
- PASS make test (incl. civ_rivals_tests, tribe_rivals_tests, binary_truth_check.py) and PASS rivals_civ, rivals_tribe in out/lab/20261217-214350.

## History
- 2026-12-17: filed from v0.8.8.5 binary-truth and UX deep audit.
- 2026-12-17: fixed in 3a2d1fd9 and verified for 0.8.8.6.
