---
id: BUG-1823
title: Creature Rivals: allied creatures in guest pack disappear whenever host enters Creature Editor due to deferred posse removal racing synchronous away_locals AddMember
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
tests: npc_tests, rp_away_play, guest_pack_recruit, pack_editor_cap, v0883_guards
signature:
docs:
related: BUG-1674, BUG-1630
---

## Report
In Creature Rivals, allied creatures recruited into a guest's pack vanished whenever the host entered the Creature Editor.

## Root cause
Observed in `mods/coop/npc.cpp` (`tick_frame`, `guest_pack_untrack_id`, `away_locals`):
- When `away && !g_host_away` fired on host editor entry, `destroy_proxy(id)` called `guest_pack_untrack_id`, which deferred `a_UiRemovePosse`, `a_NmRemovePosse`, and `destroy_creature` onto the FIFO `run_outside_frame` queue (`g_out_tasks`).
- Two lines later, `tick_frame` called `away_locals(now, true)` synchronously inside `Present` before `run_outside_frame` drained. Because `mPosseMembers` still held all old proxies at full cap, `a_PosseAdd(posse, c)` failed for the local pack replacements, and then `run_outside_frame` wiped the old proxies and their UI cards.
- In addition, `away_locals` only checked `game::species_by_key(sn.key)` without falling back to `creations::local_species(sn.key)` for remapped host species.

## Fix
- Added `COOP_FIX("npc.away_pack_order", "BUG-1823")` and `npc_rules::away_locals_generation_valid()` (`mods/coop/npc_proxy_rules.h`, `mods/coop/npc.cpp`).
- Scheduled `away_locals(now, true)` via `H->run_outside_frame` after all `destroy_proxy(id)` calls so the FIFO `g_out_tasks` queue empties `mPosseMembers` and removes old proxy UI cards before spawning local replacements and calling `a_PosseAdd`. Guarded the deferred callback with `g_away_locals_gen` so a fast host return or stage exit cancels stale spawns.
- Added `creations::local_species` fallback in `away_locals`, and scheduled `clear_away_pack_locals(true)` via `run_outside_frame` on host return so away pack locals clear before returning `guest_pack_sync()` adds host pack proxies back.

## Verification
no-fail-run: deferred FIFO queue race verified via unit tests and live away-play and guest pack recruitment/editor regression runs.
- Unit tests (`make test`): `tests/npc_tests.cpp` verifies `npc_rules::away_locals_generation_valid` across generation mismatch, host return, role change, and stage exit.
- PASS `rp_away_play` (`out/lab/20261213-174422`: host editor entry handed 20/20 NPCs over cleanly outside frame), `guest_pack_recruit` and `pack_editor_cap` (`out/lab/20261213-174731`), and `v0883_guards` (`out/lab/20261213-175310`), 0 caught faults.

## History
- 2026-12-13: opened from GitHub #228 Creature Rivals report.
- 2026-12-13: fixed in `e7cb327b` (`0.8.8.3`), verified via unit tests and live SPORE-lab runs (`out/lab/20261213-174422`, `out/lab/20261213-174731`, `out/lab/20261213-175310`).
