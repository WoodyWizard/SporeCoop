---
id: BUG-2099
title: space, squadron: fix 29 Space Stage, Squadron, and Space Rivals bugs including 5 P0 crashes/wipes and v0.8.11/v0.8.12 colony wire compat (Pass 3)
status: fixed
kind: crash
stage: Space
reported: 2026-12-26
source: Pass 3 full-codebase audit (PRB-01, PRB-02, PRB-04 space_allies, SGA-01..SGA-04, SGA-06..SGA-20, SGA-26..SGA-33)
role: both
versions: 0.8.12
fixed_in: 0.8.13
branch: main
commits: 65ce124b e7a24325 8bceb885
tests: make test, make test-win, space_coop, space_save_strip, space_colony_rejoin, space_items_rejoin, rivals_space
signature: 0x00B22566
docs: docs/04-netcode.md
related: BUG-2092
---

## Report
Pass 3 auditing of `mods/coop/space*.{cpp,h}` and `mods/coop/squadron.{h,cpp}` uncovered 29 verified bugs (including 5 P0 crashes/wipes/security DoS and 1 breaking v0.8.11 <-> v0.8.12 wire mismatch):
- `PRB-01` (P0, overlaps `SGA-07`): `mount_adventure_dbpf` called lockless `cResourceManager::RegisterDatabase` (`0x008E1000`) without `RmListLock`, leaked handles/DBs on failure, and `K_ADV_MISSION` (`mission_id == 0`) bypassed fix/Rivals/Ally/`g_adv_dbpf_asked` gates and wrote/mounted unvalidated arbitrary blobs at priority `2500`.
- `SGA-01` (P0, v0.8.12 regression): `place_uber_and_restamp` called `__thiscall Simulator::GetAllUFOs` (`0x00AD4930`) via `cdecl_call` with garbage `ECX` and iterated `[list+4..list+8)` slack memory (instant AV crash placing an Uber Turret).
- `SGA-02` (P0, v0.8.12 regression): `h_TerraformUpdate` iterated `cGameNounManager::GetAllCities` (`0x00ACE200`) at `+4/+8` slack memory instead of `+0/+4`, dereferencing uninitialized pointers during Terraforming 101 Phase 3.
- `SGA-03` (P0): Space Rivals War colony capture left captured `sid`/`pid` in `space_allies` mirrors so `apply()/unapply()` wiped Winner's newly conquered colony back to unowned tech-0; nested `h_CaptureSystem -> h_TransferStar` duplicated `OP_COLONY_CAPTURED`; Loser omitted `ClearCivData` (`0x00B8DFB0`) and spun `run_outside_frame` at 60 Hz while landed.
- `SGA-04` (P0, v0.8.12 regression): `is_mirror_save_strip_noun` stripped `cCity`/`cVehicle` without stripping mirror-owned `cCivilization`, `cCityWalls`, `cCityTerritory`, `cOrnament`, and `cCreatureCitizen`, baking `nullptr` into `cCivilization::mCities (+0x9C)` and crashing deterministically at `0x00B22566` on reload liftoff.
- `PRB-02` + `SGA-32` (P1/P2, v0.8.12 wire break): `put_cities_v2` emitted version `0x02` blobs without bumping `FAMILY(space)` or gating on peer minor version (breaking v0.8.11 peers), downgraded emptied ornaments back to v1, and skipped `WriteCityData` on landed edits.
- Additional P1/P2 fixes (`SGA-06..20`, `SGA-26..31`, `SGA-33`, `PRB-04`): `PO_BUILDING` health/re-broadcast/duplicate-spawn fixes (`SGA-06`), `adv_mission_tick` and Space/Squadron `Present()` deferrals + unload cleanup (`SGA-07`, `SGA-09`), hired allied Posse UFO (`mUFOType == 3`) friendly/Rivals-War handling (`SGA-08`), Wildlife Sanctuary key offset `+0x1C` (`SGA-10`), eradication cache pruning & invalid-key filter (`SGA-11`), `space_finale` world-change reset (`SGA-12`), unified Space Rivals gating across 17 `space_trade`/`space_planets`/`space_badges` sites (`SGA-13`), contract Wave 1 -> Wave 2 mission abort (`SGA-14`), 3-4p spice-taken poll before overwrite (`SGA-15`), `K_STAR_OWNER` colony downgrade before `TransferStarOwnership` + dedicated liftoff task (`SGA-16`), GD-47 `DeclareWar`/Insult/Refuse-Tribute restriction (`SGA-17`), Space Rivals 16-entry NPC UI ranking & TurnAgainst/Protect checks (`SGA-18`), `space_allies` slot-reuse `m.id = 0xFF` reset (`SGA-19`), `g_finale` & `g_chronicle_tracker` disk persistence (`SGA-20`), `CALL_GUARD(g_reapplying_landed)` (`PRB-04`), Mind Erase spam cap (`SGA-26`), Wildlife Sanctuary T-dip preservation (`SGA-27`), `spacecoop_rescue` early-exit invincibility cleanup (`SGA-28`), `space_trade` settle/home-star guard (`SGA-29`), `space_map` layout-hash dedup (`SGA-30`), 3-4p contract accept unlock (`SGA-31`), and `OP_COLONY_CAPTURED` `loser_id` validation (`SGA-33`).

## Root cause
Wrong calling conventions and vector field offsets (`+4/+8` vs `+0/+4`), missing `RmListLock`/DBPF validation on received adventure packages, incomplete mirror-noun save stripping and War capture ownership handoff, unversioned v2 city blobs, and synchronous `Present()` calls.

## Fix
Implemented all 29 Space & Squadron fixes (`65ce124b`, `e7a24325`), bumped and locked `FAMILY(space)` to `1.13` with peer-minor gating for v2 city blobs (`8bceb885`), and added regression unit tests in `tests/space_tests.cpp` and `tests/squadron_tests.cpp`.

## Verification
PASS: `make -j$(nproc)`, `make test` (all 10 suites), `make test-win`, `make release-dry`, and all 5 Space live multi-instance lab tests (`space_coop`, `space_save_strip`, `space_colony_rejoin`, `space_items_rejoin`, `rivals_space`; 0 faults, 0 hook errors).
no-fail-run: verified against retail EP1 `SporeApp.exe` (`dc04aee5`) disassembly, C++ unit/sanitizer suites, and live multi-instance Spore lab runs.

## History
- 2026-12-26: identified in Pass 3 audit and fixed in `65ce124b`, `e7a24325`, and `8bceb885`.
- 2026-12-26: released in 0.8.13.
