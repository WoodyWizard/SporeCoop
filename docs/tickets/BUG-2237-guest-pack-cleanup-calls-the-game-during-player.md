---
id: BUG-2237
title: Guest pack cleanup calls the game during player event dispatch before the game phase
status: open
kind: bug
stage: Creature
reported: 2026-12-29
source: Local architecture review, December 29
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1256, BUG-1533, BUG-2222, BUG-2223
---

## Report
A host processing a leave for the owner of a recruited Creature pack member calls the game removal routine
during player event dispatch. This breaks the phase separation required by lifecycle.h:172-187. A crash or
reentrancy failure was not required for the observation and has not been verified.

## Root cause
session_glue.cpp:2091-2098 dispatches a player leave via fire_player. lifecycle.h:345-354 calls fire with
game_ok=false. npc.cpp:6073-6090 registers npc.player with needs_game=false yet release_player_pack (7350-7395)
can immediately reach host_pack_remove_creature (1983-1996) and o_PosseRemove. The normal game phase starts
after update_receive at coop.cpp:1117-1118. The legacy direct path also needs review.

## Fix
Open. Detach the old owner's pack records synchronously and schedule only the game work. Revalidate world,
creature identity and ownership before removal. Simply moving the entire hook into the supersedable queue risks
losing cleanup when a player slot is reused. Cover both player event dispatch paths.

## Verification
An offline fixture used lifecycle.h, social_logic::PackOwners, the actual registration and the three NPC
functions with instrumented game adapters. A leave for another slot produced zero removals. Owner leave produced
one before pump_game. Setting just needs_game in a control moved removal after the pump but also retained
ownership until then. No game run.

## History
- 2026-12-29: Opened during the architecture review of main at c4c41e0d.
