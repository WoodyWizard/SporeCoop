---
id: BUG-9384
title: Upstream fixes ported, batch 3: end of Tribe (BUG-1325), Civ shots (BUG-1322), load on a lost device (BUG-1537), Space planet sync (BUG-1614 / 1615), saves while paused (BUG-1577) and dropped saves (BUG-1413), received parts (BUG-1616)
status: fixed
kind: bug
stage: multi
reported: 2026-12-03
source: upstream SporeCoop (0.7.15.4 .. 0.8.2.8; decision 9A A, batch 3)
role: both
versions: 0.7.14.1-lineages73-dev and before
fixed_in: 0.7.14.1-lineages74-dev
branch: feat/lineages-alpha
commits: 1bbb7e20
tests: tools/qa_win (manual, 2026-12-03, Space, Jiff Peanutbutter, host and guest): coop.space planets detail with space.name_seed / space.spice_seed on and off, coop.save asplayer, the pause menu during a join
signature:
docs:
related: BUG-9381 BUG-9382 BUG-9383
switch: civ.shot_target_listed tribe.city_hall_cinematic world.load_active_device world.share_not_paused world.save_retry space.seed_eco space.star_gen_sync space.name_seed space.spice_seed
---

## Report
Decision 9A A, batch 3 (9D B: release after this batch): upstream SporeCoop fixes outside its gamefixes file.

| Upstream | What players saw | Lineages port |
|---|---|---|
| BUG-1322 (80efe56e) | Civ: the host crashed (a jump to 0xCCCCCCCC) from its shot observer when a shooter or target was no listed object | civ.cpp: `civ.shot_target_listed`, shot_obj_ok (game::listed, once per object and frame) |
| BUG-1325 (80efe56e) | end of Tribe: the City Hall cinematic dropped while another played; no vehicle editor, the advance ran the graduation again and faulted on the null food mat | tribe.cpp: TribeStage_Graduate hook, `tribe.city_hall_cinematic`, `coop.tribe graduation / gradcine`; the null destroy guard came with batch 1 |
| BUG-1537 (45e02271) | a load while the window was minimized or the D3D9 device lost: nest terrain 1.3-3 m below the host's | world.cpp: `world.load_active_device`, device events, `coop.worldfix devbusy` |
| BUG-1614 (110d0ec1) | Space: different planets of one star (local Sporepedia picks shifted the seeded generator; a mission's planet template only in one game) | spacecoop.cpp: `space.seed_eco` (3 hooks), `space.star_gen_sync` (MSG_SPACE kind 82, space_planets.cpp; the host passes a guest's on, a joining player gets the kept ones) |
| BUG-1615 (e131fc9b) | Space: the same planet with different names and spice | spacecoop.cpp: `space.name_seed`, `space.spice_seed` (AssignPlanetSpice hook), `coop.space planets detail` |
| BUG-1577 (8021d561) | a world share's save during the host's pause menu or Save and Exit dialog broke the save slot | world.cpp: `world.share_not_paused`, read from the game's pause reasons (we have no upstream busy model) |
| BUG-1413 (0b6e70d2) | the player's own Save right after a mod save was dropped without a word | world.cpp: `world.save_retry`, SaveGame_MessageHandler hook, `coop.save asplayer`, box counters |
| BUG-1616 part (d1fcf3fc) | a shared creature with run-packed part ids was refused or crashed | creations.cpp: model_part_refs reads runs inside ids (not patched in place), ensure_content leaves those to batch 1's rigblock guard |

Not taken: upstream's Rivals parts of these commits (BUG-1576 Space Rivals editor reload, BUG-1578, Rivals respawns),
its lab tests (Linux lanes) and its diag terrain check of BUG-1537.

## Fix
As in the table. New symbols: Simulator::cStarManager::PickPlantSpecies / PickAnimalSpecies,
Simulator::cSpaceTrading::AssignPlanetSpice, SporeCoop::cSpaceTrading_BuildSpiceCommodities (from upstream).

## Verification
Windows QA on TITAN 2026-12-03, host DuoQAJiffSpace (Jiff Peanutbutter) and guest DuoQAStageGuest, -NoShare- names.
* All 9 switches listed on; `coop.tribe graduation`: hooked=1.
* Space, both jump to unvisited stars (`coop.space jumpto`), `coop.space planets detail`:
  * fixes on, 0046101B (8 planets), 004A0014, 0046002B, 00460028: same planets and the same names in both games;
    spice the same in both (5 and 3 planets seeded) in games started fresh.
  * space.name_seed and space.spice_seed off, 00460038: all 5 names differ and 3 of 4 spices differ (FAIL as expected).
  * Pitfall: after `mod.reload coop` the AssignPlanetSpice hook was not in (spices_seeded stayed 0, the spice differed
    on 004A0014 and 0046002B); after a restart it seeded. Test spice on a fresh start.
* `coop.save` then `coop.save asplayer` 1 s later: box dropped=1 reposted=1 lost=0.
* The guest left and joined again while the host's pause menu was open: "the share save for player 1 waits while the
  pause menu is open"; after the menu closed the save went out and the guest was back in the world.
* `coop.worldfix devbusy`: status shows the wait; one load of the host was delayed and then went on by itself.
* 0 faults and 0 errors in both logs.
no-fail-run: the Civ shot, the end of Tribe race, the lost device and the run-packed parts were not reproduced on TITAN; the save retry, the pause guard and the star template sync were checked with the fix on only.

## History
- 2026-12-03: opened; batch 3 ported and checked on feat/lineages-alpha.
- 2026-12-04: released in 0.7.14.1-lineages74-dev.
