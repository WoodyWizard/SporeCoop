---
id: BUG-2047
title: "Space: missing floating ship combat HP rollovers on intercepted mirror, rival, and escort UFO hits"
status: fixed
kind: bug
stage: Space
reported: 2026-12-22
source: UI audit + binary census
role: Both
versions: 0.8.9.1
fixed_in: 0.8.9.1
branch: main
commits: a454c512 f13fbbbf
tests: coop_space_rivalry.py, coop_space_fleet.py
signature:
docs:
related: BUG-1645, BUG-1668, BUG-1769
---

## Report
In Space Stage combat, when a player shot an enemy mirror UFO (Guest hitting Host's mirrored ships), a rival player ship (Space Rivals War PvP), or a partner escort ship mirror, the native floating ship combat HP rollover bar did not appear above the damaged ship.

## Root cause
`squadron.cpp`'s `h_TakeDamage` intercepted and early-returned `0` on three co-op routing paths (`is_escort_mirror`, `rivalry::on_hit`, and Guest hits on `mirror_id`) before `cCombatant::TakeDamage` reached `Combatant_ShowRollover` (`0x00BFCBC0` at `0x00BFD122`).

## Fix
Added `space.ufo_combat_rollover` (`BUG-2047`, default `true`) in `mods/coop/squadron.cpp` using binary-verified `SporeCoop::Combatant_ShowRollover` (`0x00BFCBC0`):
- Implemented `show_ufo_combat_rollover(u, att, me, dmg)` checking finite `dmg > 0`, `att == me`, `victim != me`, and readability, and invoked it immediately before `return 0` at all three early-return interception sites in `h_TakeDamage`.
- Disable switch: `coop.fix space.ufo_combat_rollover off`.

## Verification
- Live `SPORE-lab` verification (lanes 4 & 6, 0 faults on Host & Guest): `coop_space_rivalry.py` (live War laser shots hitting rival ship) and `coop_space_fleet.py` both `RESULT: OK`.
- no-fail-run: missing floating Space combat HP rollover bar found by binary audit of `cCombatant::TakeDamage` (`0x00BFD122`); legacy behavior preserved behind `coop.fix space.ufo_combat_rollover off`.

## History
- 2026-12-22: opened and fixed (`space.ufo_combat_rollover`).
