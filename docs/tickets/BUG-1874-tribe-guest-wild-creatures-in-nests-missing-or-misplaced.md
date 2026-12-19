---
id: BUG-1874
title: Tribe: wild creatures in nearby nests are invisible or misplaced on guests
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-18
source: Discord #general report (2026-12-18) + live SPORE-lab audits
role: both
versions: 0.8.8.6
fixed_in: 0.8.8.7
branch:
commits: bd8de3df
tests: make test, tribe_far, tribe_rejoin_npcs, rivals_tribe, rivals_tribe_abilities_pets
signature:
docs:
related: BUG-0591, BUG-0691, BUG-1556
---

## Report
A player in Discord `#general` reported that in Tribe Stage only the host could see nearby wild creatures in their nests.

## Root cause
Live `SPORE-lab` audits in Tribe Together and Tribe Rivals plus disassembly of `Relevance_Tick` (`0x00AD2300`) exposed five interacting causes:
1. `mods/coop/view_centres.cpp`: in Tribe Stage Spore pushes two relevance spheres into `mgr+0x20`: `b[0]` is the player village (`enter=75 m, leave=112 m`) and `b[1]` is the camera (`enter=100 m, leave=150 m`). `h_Relevance` copied `b[0]`'s smaller `75 m / 112 m` radii onto every partner view sphere, leaving nests at `75..100 m` from a guest's camera enabled on the guest (whose `update_filter` destroyed local spawns) while disabled (`en=0, members=0`) on the host. In Tribe Rivals, the host also never added each guest's rival village as a `75 m / 112 m` relevance sphere.
2. `mods/coop/npc.cpp` (`proxy_herd`): `g_local_herds[hk]` cached a single herd globally per species and the noun-list fallback picked the first matching nest herd regardless of distance or enabled state, dumping proxies of multi-nest species into a distant or disabled nest `127..150 m` away while the nearby enabled nest stayed empty (`members=0`).
3. `mods/coop/npc.cpp` (`host_tick`) and `mods/coop/modes.cpp` (`rts_fill`): `kRelevance = 110 m` for RTS view spheres was smaller than Spore's `150 m` Tribe camera leave radius, and when the guest cursor hovered over sky/HUD/minimap (`mouse_on_planet` false), `rts_fill` froze the guest's view sphere instead of falling back to the viewport center raycast.
4. `mods/coop/npc.cpp` (`guest_tick`): if a custom/pollinated wild species bundle arrived after `MSG_NPC_SPAWN`, `guest_tick` only retried `species_by_key` and `host_species` without checking `creations::local_species(px.key)`.
5. `mods/coop/npc.cpp`: live proxy visibility restore (`+0x135=1`, `~0x800`, `ac+0x80=1.0f`), `check_listed()`, and `h_CreatureViewUpdate` / `g_lod_centres` only ran for Creature Stage (`in_creature_stage()`), skipping Tribe Stage wild proxies.

## Fix
- `mods/coop/view_centres.cpp`: compute partner sphere radii from the widest game sphere in `b[0..own-1]` (`100 m / 150 m` in Tribe Stage), and in Tribe Rivals append a `75 m / 112 m` village sphere for each active partner's rival village (`tribe_rivals::tribe_of_player`).
- `mods/coop/npc_logic.h` + `mods/coop/npc.cpp`: added `pick_best_nest_herd_index()` and `find_best_nest_herd()` to assign proxies (and `away_locals`) to the nearest live nest herd of the species (preferring enabled `+0x218` nests on near ties within 15 m), only reusing `g_local_herds[hk]` within 60 m; widened RTS view relevance (`kRtsViewRelevance = 150 m`); added `creations::local_species()` retry in `guest_tick`; extended `check_listed()`, live proxy visibility restore, and `h_CreatureViewUpdate` / `g_lod_centres` to Tribe Stage.
- `mods/coop/modes.cpp`: extracted `screen_point_on_planet()` and added viewport-center fallback when the mouse cursor is off-planet or over HUD/minimap in RTS stages.

## Verification
- no-fail-run: reproduced directly via live SPORE-lab memory/herd probes on v0.8.8.6 (0c3a8150) before fix (Tribe Together multi-nest proxies dumped into a disabled nest 127..138 m away with en=0, members=6, near_home=0 while the nearby nest stayed members=0; Tribe Rivals nests at 76..99 m from guest's rival village en=0, members=0 on Host and proxies at 50 m dumped 150 m away into Host's nest) and confirmed fixed live after bd8de3df (Tribe Together: 29 guest proxies, misplaced=0, max_d_herd=44.5 m; Tribe Rivals actual rival village (327,-157,352): 5/5 nests <100 m enabled & populated on Host including 76.4 m, 94.9 m, 99.1 m, 31 near-village guest proxies, misplaced=0, max_partners=2, and <74 m village nests remain en=1 when guest cursor pans 300 m away).
- PASS `make test` (incl. `test_nest_herd_pick` in `tests/npc_tests.cpp`), `binary_truth_check.py`, and `SPORE-lab` `tribe_far`, `rivals_tribe`, `rivals_tribe_abilities_pets` (`out/lab/20261218-203050`), `tribe_rejoin_npcs` (`out/lab/20261218-203600`).

## History
- 2026-12-18: filed from Discord `#general` report and live `SPORE-lab` audits in Tribe Together and Tribe Rivals.
- 2026-12-18: fixed across `view_centres.cpp`, `modes.cpp`, `npc_logic.h`, and `npc.cpp`; verified live in `SPORE-lab` and unit tests.
- 2026-12-18: released in 0.8.8.7.
