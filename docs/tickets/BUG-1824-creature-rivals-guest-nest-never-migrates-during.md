---
id: BUG-1824
title: Creature Rivals: guest nest never migrates during evolution because CreatureGame_NestHerdFor only matches herds with guest custom species
status: fixed
kind: bug
stage: Creature
reported: 2026-12-13
source: GitHub #228 (2026-12-12, 0.8.8.2)
role: guest
versions: 0.8.8.2
fixed_in: 0.8.8.3
branch: main
commits: e7cb327b
tests: creature_rivals_tests, v0883_guards, rivals_creature
signature:
docs:
related: BUG-1678, BUG-1652
---

## Report
In Creature Rivals, the guest's nest never migrated when evolving to higher brain tiers, leaving the guest stranded at their starter nest throughout Creature stage.

## Root cause
Observed in GOG 2024 (`dc04aee5`) disassembly of `CreatureGame_AfterEditor` (`0x00D41220..0x00D412CD`) and `CreatureGame_NestHerdFor` (`0x00D40AF0..0x00D40C18`):
- When brain evolution crosses a migration threshold, `AfterEditor` sets player property `0x514A219 = 1`, invalidates the old herd's brain range to `[5, -1]`, and calls `CreatureGame_NestHerdFor(0)`.
- `NestHerdFor` scans planet herds matching `[herd+0xA4] == PlayerSpecies` (the guest's custom species). Because no other herd on the host's planet has the guest's custom species, `o_NestHerdFor(0)` returns `avatar_herd` (the same nest), causing `0x00D412CD` to immediately delete `0x514A219` and cancel migration.

## Fix
- Added deterministic `creature_rivals_logic::select_migration_nest()` in `mods/coop/creature_rivals_logic.h` selecting a reachable, unoccupied, non-epic, non-extinct, same-landmass wild nest herd for the guest's current brain level (excluding the current nest, host nest, other players' nests, and preserved disconnected nests, preferring brain-tier matching nests at 60-260 m travel distance).
- Added `COOP_FIX("rivals.creature_guest_migrate", "BUG-1824")` and `prepare_guest_migration_target()` in `mods/coop/creature_rivals.cpp`. When `h_NestHerdFor` is called by non-mate callers while `guest_migration_active()` is true and `o_NestHerdFor` returns null, the same nest, or a rival-occupied nest, it prepares `g_guest_mig_target` (saving original wild species/evo/scale/brain range for `save_start`/`save_end` and cancellation cleanup), stamps guest species and `[brain, 4]` range, and returns it so `AfterEditor`, waypoint tooltips, and `JoinNestHerd` all work natively.
- Updated `guest_sync_own_herd_species()`, `restore_nest_herd()`, `save_start()`, and `save_end()` to also preserve/restore herd brain range (`+0x120/+0x124`), transfer `g_guest_mig_target` metadata into `g_nests[me]` upon arrival (then send `kSkNestMigrate`), and cleanly restore `g_guest_mig_target` if migration is cancelled.

## Verification
no-fail-run: pre-fix NestHerdFor(0) returned starter nest h0 on guest; verified live in v0883_guards picking a distinct reachable unoccupied destination nest and restoring cleanly on cancel.
- Unit tests (`make test`): `tests/creature_rivals_tests.cpp` verifies `select_migration_nest` across exclusions, occupied clearance, epic/extinct rejection, ocean deprioritization, exact vs broad brain tiers, multi-tier migration, and empty fallback.
- PASS `v0883_guards` (`out/lab/20261213-175310`): live Guest Creature Rivals migration probe (`brain=1`, `0x514A219=1`) picked distinct unoccupied nest `0x1022ea18` (`143.8 m` from starter `0xfe0fc20`, `79.2 m` from host `0x11dc6040`), and clearing `0x514A219` cleanly restored `0xfe0fc20`, 0 caught faults.
- PASS `rivals_creature` (`out/lab/20261213-174422`), 0 caught faults.

## History
- 2026-12-13: opened from GitHub #228 Creature Rivals report.
- 2026-12-13: fixed in `e7cb327b` (`0.8.8.3`), verified via unit tests and live SPORE-lab runs (`out/lab/20261213-174422`, `out/lab/20261213-175310`).
