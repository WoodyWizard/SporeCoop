---
id: BUG-1678
title: "Creature: Guest pack-member kills steal 100% DNA/trait/extinction to Host, pack/family bypass Rivals peace, h_IsPlayerSpecies short-circuits Host family, and wild NPCs inherit Host attitude"
status: fixed
kind: bug
stage: Creature
reported: 2026-12-09
source: Cluster B & C audit of SporeApp.exe (0x00C07B76, 0x00D40AF0), npc.cpp:4629, creature_hp.cpp:297, creature_rivals.cpp:2106, 2218
role: guest
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: 385318f7, 87a24c3f, 9331a44f
tests: rivals_creature, guest_befriend_creature, tests/creature_rivals_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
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
- Redirected Guest pack-member lethal hits on wild NPCs inside `actor::Scope` (`g_in_pack_kill_credit`) in `mods/coop/npc.cpp` (`damage_filter()`) so kill DNA, Predator trait progress, and species extinction credit go to the owning Guest, and enforced Creature Rivals pack/family-vs-pack/family peace even when `attacker != av` (`385318f7`).
- Evaluated Creature Rivals `CreatureSocialMode` before `if (r)` in `h_IsPlayerSpecies` (`mods/coop/creature_hp.cpp`, `385318f7`).
- Returned wild archetype baseline (`tun+0x390` / `kRelNeutral`) instead of falling through to Host's native table for unencountered Guests in `override_relationship()`, and split `h_NestHerdFor` by return address (`DramaManager_Update`, `BT_MatingCallTick`, `BT_MateTick`) so mate callers always get Guest's rival nest during pending migration in `mods/coop/creature_rivals.cpp` (`87a24c3f`).
- Verification scope: `make test` + broad live SPORE-lab PASS (`out/lab/20261209-144554` `rivals_creature`, `guest_befriend_creature`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-144554 (rivals_creature, guest_befriend_creature).

## History
- 2026-12-09: opened from Cluster B and C Creature ownership expansion audits.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
