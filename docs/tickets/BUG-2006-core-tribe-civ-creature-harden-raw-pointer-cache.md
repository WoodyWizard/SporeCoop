---
id: BUG-2006
title: Core, Tribe, Civ, Creature: harden raw pointer caches and hooks against UAF with LiveRef serials and DestroyInstance cleanup
status: fixed
kind: crash
stage: All
reported: 2026-12-22
source: Wave 2 anti-pattern and lifetime audit
role: host,guest
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: 66426dd9
tests: make test, puppet_tuning, tribe_coop
signature:
docs:
switch: none (memory-safety / UAF hardening across cross-frame caches)
related: BUG-1994
---

## Report
Cross-frame raw pointer caches across core, Creature, Tribe, and Civ modules could dereference recycled Spore allocator addresses after `DestroyInstance` freed an object:
1. `mods/coop/game.cpp`: holds, hangs, `destroy_pending`, and `g_our_herds` lacked serial validation / immediate `place_release(obj)` on `DestroyInstance` and lifecycle registration.
2. `mods/coop/player_rules.cpp`: `g_ufo_mirrors`, `g_carried`, `g_thrown`, `g_puts`, and `g_synced` stored raw pointers without `LiveRef` serial validation, and PvP stun/spit paths lacked stage/range validation.
3. `mods/coop/wsync.cpp` (`g_goal_target`), `mods/coop/modes.cpp` (`space_retired`), `mods/coop/npc.cpp` (`sync_entries`), `mods/coop/tribe.cpp`, `mods/coop/tribe_mirrors.cpp`, `mods/coop/drama.cpp`, `mods/coop/civ_tables.cpp`, `mods/coop/civ_shots.cpp`, `mods/coop/civ_arrival.cpp`, and `mods/coop/world.cpp` (`g_share_serial`/`g_share_asked`) held raw pointers or un-reset lifecycle state across frames/rebuilds.

## Root cause
Raw `void*` keys and pointers were checked only with `object_alive()` (which returns true when Spore reallocates a new object at the same address) instead of `game::LiveRef` (pointer + monotonic serial + noun) and immediate `DestroyInstance` teardown.

## Fix
- Added serial tracking, `LIFECYCLE_STATE`, and immediate `place_release(obj)` inside `DestroyInstance` in `mods/coop/game.cpp`.
- Migrated `g_ufo_mirrors`, `g_carried`, `g_thrown`, `g_puts`, and `g_synced` in `mods/coop/player_rules.cpp` to `LiveRef` / serial keys and validated PvP stun/spit stage, live sender, and 80 m range.
- Migrated `g_goal_target` (`wsync.cpp`, using verified `kTribeNoun = 0x018C6D19u`), `space_retired` (`modes.cpp`), `sync_entries` (`npc.cpp`), and tribe/drama/civ/world pointer caches (`tribe.cpp`, `tribe_mirrors.cpp`, `drama.cpp`, `civ_tables.cpp`, `civ_shots.cpp`, `civ_arrival.cpp`, `world.cpp`) to `LiveRef` + lifecycle hooks.
- Tightened `tools/ratchet_baseline.json` `object_alive` ratchet from `91` down to `87`.

## Verification
- no-fail-run: verified via `tools/ratchet_lint.py` (baseline lowered 91 -> 87), `make test` (ASan/UBSan/TSan), and live multi-stage lab tests.
- PASS `make test` (0 warnings, ratchet check clean), Wave 3 Red-Team Peer (5/5 stages, 0 faults), and live lab `out/lab/20261222-105725` (`puppet_tuning`, `tribe_coop`, `tribe_coop_fps15burst`).

## History
- 2026-12-22: filed and fixed during Wave 2 anti-pattern/lifetime audit.
- 2026-12-22: released in 0.8.10.
