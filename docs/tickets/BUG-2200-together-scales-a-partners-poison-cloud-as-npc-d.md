---
id: BUG-2200
title: Together scales partner poison clouds as NPC damage when friendly fire is enabled
status: open
kind: bug
stage: Cell
reported: 2026-12-29
source: Local module review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-0958, BUG-1552, BUG-1685, BUG-2076
---

## Report
In Cell Together with friendly fire on, poison created by a partner can deal the NPC damage multiplier to a
player. At 200 percent, a two-HP hit removes four HP. The rule in mods/coop/party_difficulty_logic.h:10-13
reserves these multipliers for player versus NPC damage.

## Root cause
mods/coop/cellsync_combat.cpp:792-815 allows the cloud and records its player owner for revive exclusion, but
sets rivals_poison_pvp only in Rivals. At 844 this narrower flag is passed as the generic player-hit exclusion
to apply_cell_party_extra_damage at 692-716. A cloud is distinct from its owner's puppet, so the direct pointer
match in mods/coop/coop.cpp:3881-3886 does not exclude it. The Together hit therefore changes HP and the NPC
fractional carry.

## Fix
Open. Classify allowed player-owned clouds independently of Rivals kill credit and pass that classification into
the damage adjustment. Preserve NPC poison, friendly-fire refusal, revive attribution and the Rivals kill path.

## Verification
A synthetic owned cloud and a nonlethal two-HP game hit ran through the production permission, attribution and
damage adjustment blocks. With friendly fire on, owner 1 was recorded both times. Loss was two HP at 100 percent
and four at 200 percent. At 200 percent the same hit with friendly fire off was refused, while a normal NPC hit
removed four. No live collision or gameplay was simulated beyond the hit.

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
