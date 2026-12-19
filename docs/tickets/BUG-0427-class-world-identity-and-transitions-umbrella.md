---
id: BUG-0427
title: class: world identity and transitions (umbrella)
status: open
kind: bug
stage: All
reported: 2026-11-01
source: generalisation audits 2026-11-01 (docs/generalisation-plan.md)
role: 
versions: 
fixed_in:
branch: fix/stability-dec19
commits: 8a24f582, 40ce8d97, ab1ee51d, f68c2c84
tests: adventure_save, world_queue, tests/core_tests.cpp, tribe_editor_world, wsync_transitions, space_down_reload, nest_mirror_epoch
signature:
docs: docs/generalisation-plan.md G10, docs/01-architecture.md#arch-world-id, docs/re/host-centric.md#host-centric-own-world
related: BUG-0074, BUG-0301, BUG-0357, BUG-0836, BUG-0839, BUG-0854, BUG-1141, BUG-1674, BUG-1747, BUG-1968, BUG-1980
---

## Report
Done: session end general (BUG-0033/0214), avatar() choke point (0264), frame_world_now (0271).
Siblings not covered: a null-local frame (host Tribe editor visit) despawns and rebuilds every NPC for guests and clears herd tables (coop.cpp avatar_change_check ~1915) (obs); Space world_epoch unverified for ship editor, outfitter, adventure: a kLoad frame can leave the ship invincible and drop owed spice (space_ext.cpp:61-91) (obs logic); several epoch rules (spaceext::world_epoch, stage_epoch, host_world); no space_ext / squadron / social / parts on_world_change; host in another stage counts neither as away nor elsewhere (coop.cpp:730-751) (obs); place probe one frame stale (coop.cpp:2345, world.cpp:784); save-safe predicate split between post and write time; queued world load can start from an adventure; leaving_stage() only in Cell modules (BUG-0308); editor settle stamps Creature only (BUG-0318).
General fix: one verified world-identity service driving every on_world_change; every queued task tagged with session/world epoch; one save-safe predicate. Outcome check: each real transition keeps the epoch and the proxies.
Source: docs/generalisation-plan.md G10.
<!-- what the player (or the test) saw, in our words; no player names, no paths from their PC -->

## Root cause
BUG-1141 consolidated stage transitions under `world_id::Tracker`. It preserves a
world through an editor and uses stage counters, the known save and root objects.
The separate Creature epoch also tracks avatar replacement (BUG-0839).
Two remaining load paths escaped the intended ownership checks. Scenario play
was treated as a safe load origin and the callback after Present was invisible
to session cleanup.

## Fix
- BUG-1968 defers a campaign request throughout an adventure, including a change
  of mode before the outside-frame callback. BUG-1980 cancels a dispatched host
  load on Leave and prevents stale callbacks consuming a later request.
- `squadron.world` and `social.world` now observe the shared lifecycle. Space's
  refund ledger uses the tracker's Space serial. BUG-0836 also checks ship identity
  before changing invincibility.
- The Space context is sampled when considering a share (BUG-0301). The write
  observer detects a later landing (BUG-0357). Save posting has its own stage,
  transition and pause checks. A successful post alone cannot prove write-time safety.

## Verification
- PASS in out/lab/20261219-144430 for `nest_mirror_epoch`. The old references
  were released and the two eggs were present after reload.
- FAIL in out/lab/20261219-144606 with `world.adventure_load` off. The standalone
  tutorial was replaced by Creature and the game logged 364 faults. PASS in
  out/lab/20261219-145505 with the guard on, a playable captain and zero faults.
  BUG-1980 has separate queue tests for Leave, replacement and repeated callbacks.
- Open check for a campaign launched from a Space save with the outfitter available.
  Record `coop.lifecycle world` and `coop.space downstate` across a real outfitter
  visit, an adventure launched from Space and the return. Verify the ship identity,
  invincibility and an owed refund. BUG-0836 could not open that outfitter. The
  standalone adventure test does not traverse those transitions.

## History
- 2026-11-01: opened.
- 2026-11-04 (fix/w43-realign, W2 of 0.7.7): one mechanism for a guest's planet after transitions: realign.cpp (the host's whole-planet list of villages, huts, tools, food mats, nests, cities every 2 s and at once after the host's load / game over reload and a guest's (re)arrival; a guest removes what the host has not through the game's own removal, fixes the buildings' health, counts what it lacks). Tribe villages and buildings done (BUG-0564, BUG-0566, BUG-0567), tools on the whole planet (BUG-0488, wobj.tools_planet); Creature nests compared (realign_creature_rejoin, the same on both after a rejoin); Civ cities compared only (no removal). Class test coop_realign_planet.py (docs/06-testing.md#testing-realign).
- 2026-11-06 (fix/w45-one-game-objects, L1 of 0.7.9): the host logs every npc::on_world_change with the count it despawns at the guests (the suspected path of BUG-0611, the brain caption after the live Cell -> Creature start); a guest's session end in Creature hands its proxies over (npc.leave_locals, BUG-0412).
- 2026-11-12 (fix/w48-own-world, O1 of 0.7.13): one check for the modules, mods/coop/own_world.h (guest: elsewhere, space_other, host_left; host: peer_here, peer_elsewhere) on host_world.h; children fixed: BUG-0797, 0803, 0816, 0818, 0819, 0809, 0801 (docs/re/host-centric.md#host-centric-own-world). The umbrella stays open (epoch per task, save-safe predicate).
- 2026-12-19: Separated the completed lifecycle migration from pending load handling and the remaining Space transition checks.
