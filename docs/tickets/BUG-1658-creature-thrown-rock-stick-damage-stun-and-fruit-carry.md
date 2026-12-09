---
id: BUG-1658
title: "Creature: thrown rock/stick damage and stun dropped (attacker == NULL), and fruit carry/throw (0x02C9CC91) unhooked"
status: open
kind: bug
stage: Creature
reported: 2026-12-09
source: Pass 3 exhaustive unhooked-actions census of CreatureStage_ContactHandler (0x00D3A0D0) and player_rules.cpp
role: both
versions: 0.8.6
fixed_in:
branch:
commits:
tests:
switch:
signature:
docs:
related: BUG-1650, BUG-1651, BUG-0458
---

## Report
1. **Thrown rock impact damage (`TakeDamage` type `6`) and rock/stick impact stun (`vt[0x94]`) are silently dropped:**
   - In `CreatureStage_ContactHandler` (`0x00D3A450` -> `0x00D3A0D0`), a thrown rock (`0x02A8FB3F`) calls `victim->TakeDamage(dmg, pol=0, type=6, pushDir, attacker=NULL)` (`PUSH 0x0` at `0x00D3A198`), and a rock or stick (`0x03A2511E`) calls `victim->vt[0x94](stunSecs)` (`0x00D3A215`).
   - On Guests, `npc.cpp:4570, 4583` require `attacker == av` (dropping all Guest thrown-rock damage to NPCs and PvP) and `player_rules.cpp:138` (`h_Stun`) requires `g_hit_attacker_fwd() == av` (dropping all Guest rock/stick stun). Meanwhile Host's `carry_tick` (`player_rules.cpp:773-774`) zeroes physics on the Guest's rock copy, so Host never simulates the collision either.
   - Even for Host -> Guest PvP, `npc.cpp:4680` drops Host thrown-rock damage because `attacker == nullptr` fails both `pvp` and `attacker != nullptr`.
2. **Carrying and throwing fruits (`cFruit`, noun `0x02C9CC91`) is completely unhooked:**
   - `player_rules.cpp:633` (`carry_noun`) only accepts rock (`0x02A8FB3F`) and stick (`0x03A2511E`), rejecting `0x02C9CC91`. Partners never see each other carrying or throwing fruits, and Guest fruit-throw impact stimulus (`BT_PostStimulus(0, 0x800)`) never reaches Host NPCs.

## Root cause
- `npc.cpp:4570, 4583, 4680` and `player_rules.cpp:138` assume combat hits always have a non-null creature attacker (`attacker == av` / `g_hit_attacker_fwd()`).
- `player_rules.cpp:633` omits `0x02C9CC91` (`cFruit`) from `carry_noun`.

## Fix
Pending.

## Verification
Pending.

## History
- 2026-12-09: opened from Pass 3 exhaustive unhooked-actions census.
