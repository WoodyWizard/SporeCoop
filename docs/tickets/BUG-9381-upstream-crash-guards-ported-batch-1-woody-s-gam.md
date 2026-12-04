---
id: BUG-9381
title: Upstream crash guards ported (batch 1): Woody's gamefixes from 0.7.14.1 to 0.8.2.10 (Cell fluid, null empire, city walls, BVH, bounding box, bone transform, missing parts, Space masks and growth, world reset, null destroys)
status: fixed
kind: crash
stage: all
reported: 2026-12-01
source: upstream SporeCoop 0.8.2.10 (decision 9A A, owner 2026-12-01)
role: local
versions: 0.7.14.1-lineages73-dev and before
fixed_in: 0.7.14.1-lineages74-dev
branch: feat/lineages-alpha
commits: 526e8ed1
tests: Windows QA 2026-12-01 (two games each: Cell Diplomavil, Creature Samuth, Space Jiff Peanutbutter; every guard installed, no fault); upstream lab tests not ported
signature:
docs:
related: BUG-9360 BUG-0304 BUG-1278
switch: content.rigblock_part_guard game.bvh_pack_guard game.city_walls_null game.destroy_null game.reset_no_walks game.spatial_bbox_null_model game.uilayout_find_null space.mission_and_growth_guards space.planet_mask_guard
---

## Report
Decision 9A A (owner 2026-12-01: "you can add all of his fixes if they help"): upstream SporeCoop's crash guards for the
base game, from our base 0.7.14.1 to 0.8.2.10. All of them live in upstream's mods/coop/gamefixes.cpp.

## Root cause
Each guard is upstream's own analysis (their tickets, numbered upstream): null or freed game objects the game reads
without a check. Not reproduced here.

| Upstream | What it guards | Switch |
|---|---|---|
| BUG-1325 / 1322 | DestroyInstance of a null object | game.destroy_null |
| BUG-1427 (their BUG-9312 before renumbering) | no object walks of the destroy hook during the galaxy menu's world reset | game.reset_no_walks |
| BUG-1363 | tests only: `coop.ufoplant` plants a ship without a model | (test seam) |
| BUG-1536 / 1538 / 1539 | Cell fluid-field callbacks after Cell shut down | (the Cell fluid guard) |
| BUG-1544 | a planet with no empire: IsContactedByPlayer, SpaceGameUI::Update | (the null empire guard) |
| BUG-1567 | Galaxy null empire, UpdateAndGetColor on a home star | (the null empire guard) |
| BUG-1576 | GetBoneTransform without an animated model | (the bone guard) |
| BUG-1589 | cCity::GetBoundingRadius without city walls (Civ world reset) | game.city_walls_null |
| BUG-1602 | City Planner anthem: FindWindowByID on a null layout | game.uilayout_find_null |
| BUG-1609 | BVH_PackNodes on a worker thread with a null child | game.bvh_pack_guard |
| BUG-1610 | SetBoundingBox without a model | game.spatial_bbox_null_model |
| BUG-1616 | EditorRigblock::Load of a part this game lacks (0x00441F3B): a stand-in part | content.rigblock_part_guard |
| BUG-1617 | Planet_MarkPlacementMask with a zero or NaN size | space.planet_mask_guard |
| BUG-1619 | Space homeworld mission and empire growth null guards | space.mission_and_growth_guards |

## Fix
* Upstream's 12 commits that changed gamefixes.cpp / .h after 0.7.14.1 were replayed onto ours one by one with
  `git merge-file` (f2b44601 e06a10c7 c67ac9af b6ed7a52 6bace456 68e4bf4d e8129a70 8021d561 344117cf 634d50f2
  04e6e3f7 d1fcf3fc). Not taken: 7f59b967 and d1802f42 (upstream retired 11 fix switches that our tests still use:
  every switch of ours stays), 6ac83cfb (upstream's own-captain feature).
* Two conflicts, both upstream dropping a switch of ours: the destroy hook (npc.stale_sender kept, upstream's shared
  creature check taken) and the ship model guard (game.ufo_model kept, the BUG-1363 test seam taken).
* Upstream BUG-1576 hooks AttachToBone 0x00C120B0: the function our BUG-9360 guard already hooks with the same null
  check (game.attach_no_model). Only its GetBoneTransform half is installed here.
* From upstream's other files: game::on_main (on our effect hooks' main thread id) and
  creations::runtime_part_substitute (the stand-in part, on our own substitution tables). Not taken yet: upstream
  BUG-1616's change to how received creations with run-packed part ids are read and accepted (creations.cpp; our
  Lineages Cache code differs there).
* 21 symbols from upstream's overrides_dc04aee5.sym as upstream wrote them (Creature_AttachToBone left out: it is our
  Creature_AttachToSocket); 25 frozen_off lines for GOG 2016 (also the four of the captain guard already in 73-dev).
* A ticket number clash: upstream's "BUG-9312" comment and switch are relabelled "upstream BUG-1427" (our BUG-9312 is
  another bug).

## Verification
Windows QA on TITAN, 2026-12-01, two QA games (-NoShare- names), this build:
* The log of each game: every new guard "on" (bone guard: GetBoneTransform=1 AttachToBone=0, as planned).
* Cell (Diplomavil): host, guest joined, both screens; the guest left; the host back to the galaxy menu (the Cell
  shutdown the fluid guard covers): both games alive.
* Creature (Samuth): host and guest in one world, own nests, Party panel.
* Space (Jiff Peanutbutter): host and guest in one system, `coop.fleet spawn` mirrored on the guest, leave and join
  again, the host back to the menu. `coop.empirecontact` and `coop.captain`: hooked, nothing guarded.
* 0 faults and 0 errors in both logs; no new crash file.
no-fail-run: the crashes are upstream's reports and were not reproduced here; upstream's lab tests (tools/tests/coop_cell_fluid_dtor.py and others) are not ported.

## History
- 2026-12-01: opened; batch 1 ported and checked on feat/lineages-alpha.
- 2026-12-04: released in 0.7.14.1-lineages74-dev.
