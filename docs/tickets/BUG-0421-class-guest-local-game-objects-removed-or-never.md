---
id: BUG-0421
title: class: guest-local game objects removed or never created (umbrella)
status: open
kind: bug
stage: All
reported: 2026-11-01
source: generalisation audits 2026-11-01 (docs/generalisation-plan.md)
role: 
versions: 
fixed_in:
branch: fix/stability-dec19
commits:
tests: creature_family_eggs, realign_creature_rejoin, tribe_tool_buy, nest_mirror_epoch, creature_eat, guest_pack_recruit, cell_part_token, tribe_level, space_shots
signature:
docs: docs/generalisation-plan.md G4, docs/re/tribe.md#tribe-level, docs/re/space.md#space-ship-state-chunks
related: BUG-0177, BUG-0316, BUG-0411, BUG-0412, BUG-0413, BUG-0488, BUG-0497, BUG-0514, BUG-0524, BUG-0557, BUG-0645, BUG-0677, BUG-1256, BUG-1973
---

## Report
Root: update_filter (npc.cpp ~212-226) deletes every guest-local creature except avatar and puppets; the Cell stray purge (cellsync.cpp ~2603-2615) deletes other local cells; squadron keeps only types 3/6. Fixed one exception at a time: BUG-0004 mate id, BUG-0014 hatch, BUG-0018, BUG-0084 posse, BUG-0111, BUG-0218, BUG-0381 NPC tribes, BUG-0384 eggs, BUG-0401 parts.
Siblings not covered: family / mate egg (BUG-0177), the guest's pack, part tokens (BUG-0316), timed spawns (BUG-0411 may be this), Space type 8 ships (envoy, ambush) destroyed at the host's place (squadron.cpp 488-510) (inf), tribe tools / hut upgrades bought on the host (cTribe +0x36C, +0x19D8) (unknown), other collectables cPlayer +0x10FC..+0x1108, corpses eaten by a guest not forwarded, fruit pools local.
General fix: keep guest-local objects by origin and role, not an id list (Space: DestroyNPCUFOs' own keep rules). Outcome check: per-kind presence digests (eggs, tribes, cities, buildings, tools, parts hash, relation table hash).
Source: docs/generalisation-plan.md G4.
<!-- what the player (or the test) saw, in our words; no player names, no paths from their PC -->

## Root cause
The original report mixes missing objects, deliberate removal of duplicate simulations
and stale identities. Keeping all local objects would, for example, restore the duplicate
system defenders in BUG-0111. The remaining questions are about which game owns a specific
actor and what the guest can actually see.

## Fix
### Current coverage
- Cell part tokens succeeded on both games whenever the token was collectible (BUG-0316,
  five successful collections). BUG-0411 covers the timed editor spawn.
- Creature mating, family eggs, pack recruitment, shared meat and fallen fruit are covered
  by BUG-0177, BUG-0384, BUG-1256, BUG-0557 and BUG-0497. The guest sends bites as
  `MSG_NPC_MEAT`. The former candidate collection at cPlayer +0x10FC through +0x1108
  contains stage traits handled by the stages row of `wsync.cpp`. Creature parts have
  their own count and key hash in `parts::census`.
- Tribe has whole-planet tool alignment, pickup of host racks, placement by guests and
  hut tier / population synchronization (BUG-0488, BUG-0514, BUG-0524, BUG-0645).
  The ornament from BUG-0528 is the attack marker in BUG-0740. The other historical
  ornament, building, target and bundle reports are fixed in BUG-0541, BUG-0602,
  BUG-0540 and BUG-0548.
- In Space, local escorts are kept (BUG-0084) and the leader supplies NPC ships.
  Type 8 includes hostile pirates. The leader already supplies their shots (BUG-0677).
  The game's `keepAmbush` flag on some transitions does not establish that all local
  type 8 ships should also be simulated while following a leader.

## Verification
- PASS in out/lab/20261219-144430, GOG 2024. `creature_family_eggs` agreed in ten
  samples, `realign_creature_rejoin` saw no missing or extra nests and
  `nest_mirror_epoch` restored both eggs without retaining either old reference.
  `tribe_tool_buy` verified a guest's new rack on the host and tool 1 in the
  member's hands on both games. This purchase test does not identify musical icons.
- Prior evidence in BUG-0645 verifies the cap and HUD after a hut upgrade. Its
  `tribe_level` debug command sets the level directly. A real upgrade through
  TRG_Upgrade still needs a check of the hut model on the guest.
- Open check for the inferred envoy case. Enter an uncontacted NPC system as a
  follower with first contact still pending, compare the contact event and the
  locally created type 8 ship before and after the first complete leader snapshot.
  Verify the mission progresses and the two games do not simulate duplicate pirates.
  Ordinary `space_shots` pirates do not exercise this path.

## History
- 2026-11-01: opened.
- 2026-11-04 (fix/w43-realign, W2 of 0.7.7): one mechanism for a guest's planet after transitions: realign.cpp (the host's whole-planet list of villages, huts, tools, food mats, nests, cities every 2 s and at once after the host's load / game over reload and a guest's (re)arrival; a guest removes what the host has not through the game's own removal, fixes the buildings' health, counts what it lacks). Tribe villages and buildings done (BUG-0564, BUG-0566, BUG-0567), tools on the whole planet (BUG-0488, wobj.tools_planet); Creature nests compared (realign_creature_rejoin, the same on both after a rejoin); Civ cities compared only (no removal). Class test coop_realign_planet.py (docs/06-testing.md#testing-realign).
- 2026-11-06 (fix/w45-one-game-objects, L1 of 0.7.9): Creature NPCs across gaps, one rule each: a frozen host still spawns the NPCs newly near a guest (npc.frozen_send, BUG-0413), a guest that leaves hands its proxies over to its own game and a rejoin keeps its own NPCs until the host plays its world (npc.leave_locals, BUG-0412), a saved partner's puppet is never an NPC (npc.stray_ids, BUG-0385). docs/re/creature.md#creature-npc-gaps. Not done here: fruit (BUG-0497), Tribe / Space ornaments (BUG-0528, BUG-0541), Civ buildings and cultural targets (BUG-0602, BUG-0540), bundles (BUG-0548).
- 2026-11-06 (fix/w45-one-game-objects): detector over smoke + play_cell/creature/tribe/civ/space + the touched tests (out/lab/20261106-021134, 20261106-023303, SPORE_DETECTOR=20): no Creature NPC row in the play runs; `Creature:host_only:creature` + `guest_local:creature` once in creature_e84, at the first join of the restarted guest (12-13 own creatures, 7-8 host NPCs without proxies), the same with SPORE_FIX_OFF=npc.leave_locals (out/lab/20261106-034058) and gone by the next read (creature_e84 checks it now, 0 own 0 s after the rejoin, out/lab/20261106-033912): a sample in the join's first frames, not this branch's rule.
- 2026-12-19: Reconciled the old sibling list and reran egg, nest and tool checks. The mission envoy and upgraded hut appearance remain unverified.
