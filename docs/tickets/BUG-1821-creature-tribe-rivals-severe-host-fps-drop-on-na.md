---
id: BUG-1821
title: Creature/Tribe Rivals: severe host FPS drop on native Windows from uncached VirtualQuery syscalls in simulation hooks (h_SpecRelGet, h_BTTick, h_NPCTickAI) and BUG-0512 guest pack target clear storm
status: fixed
kind: bug
stage: Creature
reported: 2026-12-13
source: GitHub #228 (2026-12-12, 0.8.8.2)
role: host
versions: 0.8.8.2
fixed_in: 0.8.8.3
branch: main
commits: e7cb327b
tests: v0883_guards, perf_readable, perf_readable_tribe, rivals_creature, rivals_tribe, npc_tests
signature:
docs:
related: BUG-0791, BUG-0512
---

## Report
In Creature Rivals and Tribe Rivals on native Windows, the host experienced severe FPS drops (from ~165 FPS in Cell down to 20-35 FPS in Creature/Tribe) and >20,500 repeated `BUG-0512` pack target clear log entries in a single session.

## Root cause
Observed in the host logs and code audit:
1. `skg::ReadRegionScope` only wrapped `coop::on_frame`, `coop::on_overlay`, `gamefixes::destroy_guard`, and Cell's `modes::h_SimUpdate` (keeping Cell at 165 FPS). Hot Creature and Tribe simulation hooks (`tribe::h_SpecRelGet` -> `creature_rivals::override_relationship`, `tribe::h_BTTick`, `game::h_NPCTickAI`) ran outside any `ReadRegionScope`, causing ~400 raw Windows `VirtualQuery` syscalls per frame (~93 us each on native Windows = 35-40 ms/frame).
2. `creature_rivals::herd_owner()` invoked `herd_nest_pos(herd)` (`readable` x2 + vcall) on every wild herd miss even when all assigned player nests and preserved nests already had live cached pointers.
3. In `mods/coop/npc.cpp` (`pack_spares_partners`, `BUG-0512`), `at_war_with(pup)` returned `false` when `peer_id == c_owner`, clearing `mpTarget` 60+ times/sec on guest packmates and family members legitimately following/socializing with their own owner.

## Fix
- Verified `App::cAppSystem::Update=0x007E9E80` (`thiscall void(cAppSystem*, uint32_t dt_ms) ret 4`) in `data/symbols/overrides_dc04aee5.sym` and hooked it in `mods/coop/gamefixes.cpp` under `COOP_FIX("core.sim_readable_cache", "BUG-1821")` to hold a frame-wide `skg::ReadRegionScope` across the entire simulation and render tick (reused cleanly by nested `on_frame`, `on_overlay`, `h_NPCTickAI`, `h_BTTick`, and `h_SpecRelGet` scopes).
- Cached `g_cached_saved_herds` and `g_cached_herds_complete` once per frame in `mods/coop/creature_rivals.cpp` so `herd_owner()` returns `255` for wild herds in O(1) with zero `readable()` calls or vcalls.
- Added `npc_rules::should_clear_partner_target()` in `mods/coop/npc_proxy_rules.h` and wired it into `mods/coop/npc.cpp` so a creature targeting its own owner or pack owner is never target-cleared.

## Verification
no-fail-run: native Windows VirtualQuery syscall cost (~93 us/call) is lower under Wine; verified via live A/B VirtualQuery call count measurement inside v0883_guards (396.6/frame OFF vs 26.5/frame ON = 15.0x reduction).
- Unit tests (`make test`): `tests/npc_tests.cpp` covers `npc_rules::should_clear_partner_target` across owner, pack owner, non-war rival, war rival, and sneaking cases.
- Live A/B measurement in `v0883_guards` (`out/lab/20261213-175310`): Host Creature Rivals `VirtualQuery` calls/frame dropped from **396.6** (`core.sim_readable_cache off`) to **26.5** (`core.sim_readable_cache on`) - a **15.0x reduction (93.3% eliminated)**, 0 caught faults.
- PASS `perf_readable` and `perf_readable_tribe` (`out/lab/20261213-174731`): Host 30 calls/frame (0.05% of frame) in Creature and 28 calls/frame (0.05% of frame) in Tribe.
- PASS `rivals_creature` and `rivals_tribe` (`out/lab/20261213-174422`), 0 caught faults.

## History
- 2026-12-13: opened from GitHub #228 host performance report and logs.
- 2026-12-13: fixed in `e7cb327b` (`0.8.8.3`), verified via unit tests and live SPORE-lab A/B runs (`out/lab/20261213-174422`, `out/lab/20261213-174731`, `out/lab/20261213-175310`).
