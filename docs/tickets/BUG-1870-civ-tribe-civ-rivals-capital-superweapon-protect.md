---
id: BUG-1870
title: Civ, Tribe: Civ Rivals capital superweapon protection treats Static Bomb (9) as friendly buff and Tribe Rivals draft fallback uses Torch (1) instead of Axe (2)
status: open
kind: bug
stage: Tribe, Civ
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
In Civ Rivals, rivals could drop hostile Static Bomb ($2,000) directly onto protected capitals to disable all turrets/buildings/vehicles; in Tribe Rivals, empty-mask draft fallback offered Flaming Torches instead of Stone Axes.

## Root cause
(1) civ_rivals_logic.h:972-978 omitted sw_type==9 (Static Bomb, 0x01469290) from is_hostile_targeted_superweapon(); (2) tribe_rivals_logic.h:1139-1144 used bit 1 (Flaming Torches) instead of bit 2 (Stone Axes).

## Fix
Planned for v0.8.8.6.

## Verification
Pending implementation and test runs.

## History
- 2026-12-17: filed from v0.8.8.5 binary-truth and UX deep audit.
