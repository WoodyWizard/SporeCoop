---
id: BUG-1678
title: "Creature: Guest pack-member kills steal 100% DNA/trait/extinction to Host, pack/family bypass Rivals peace, h_IsPlayerSpecies short-circuits Host family, and wild NPCs inherit Host attitude"
status: open
kind: bug
stage: Creature
reported: 2026-12-09
source: Cluster B & C audit of SporeApp.exe (0x00C07B76, 0x00D40AF0), npc.cpp:4629, creature_hp.cpp:297, creature_rivals.cpp:2106, 2218
role: guest
versions: 0.8.6
fixed_in:
branch:
commits:
tests:
switch:
signature:
docs:
related: BUG-1471, BUG-1604, BUG-1606, BUG-1650, BUG-1652
---

## Report
Five Creature Stage ownership bugs found across `SporeApp.exe` and `mods/coop/`:
1. **Guest recruited pack member killing a wild NPC steals 100% DNA, Predator trait progress, and species kill/extinction credit to HOST (`0x00C07B76..0x00C07C10`):** Because Guest pack members live in Host's `mPosseMembers`, `attacker->IsPlayerOwned()` returns `true` on Host with `actor::current() == kNone`, giving Host all kill DNA, Predator trait progress (`h_AddTrait`), and species kill credit while Guest gets 0 (both `own_progress`/`own_history` Together and Creature Rivals).
2. **Neutral/Allied pack & family creatures kill each other unblocked in Creature Rivals (`mods/coop/npc.cpp:4629-4645`):** `damage_filter` only checks `allow_pvp_damage` when `attacker == av`, skipping pack/family-vs-pack/family combat.
3. **`h_IsPlayerSpecies` (`mods/coop/creature_hp.cpp:297-319`) short-circuits on `o_IsPlayerSpecies == true`:** On Guest in Creature Rivals `own` mode, `o_IsPlayerSpecies(host_family)` returns `true` at line 301 BEFORE reaching the line 313 Rivals check, making Guest treat Host's Neutral/Allied home-nest family as Guest's own species (`Pack Recruit` mode 4).
4. **Wild NPCs inherit Host's `cSpeciesRelationshipManager` attitude toward unencountered Guests (`mods/coop/creature_rivals.cpp:2218-2232`):** When `rel == kRelNone`, `override_relationship` falls through to Host's native table, so Host angering species X makes X attack Guests on sight.
5. **`h_NestHerdFor` (`mods/coop/creature_rivals.cpp:2106-2109`) returns Host's species nest during `guest_migration_active()`**, re-breaking `BUG-1604` Mate spawning while a Migrate goal is pending.

## Root cause
- Missing `actor::Scope` / kill redirection for Guest-owned pack attackers in `TakeDamage`; `attacker == av` guard in `npc.cpp:4630`; early `if (r)` return in `creature_hp.cpp:301`; fallthrough to Host's table in `override_relationship`; missing return-address split in `h_NestHerdFor`.

## Fix
Pending.

## Verification
Pending.

## History
- 2026-12-09: opened from Cluster B and C Creature ownership expansion audits.
