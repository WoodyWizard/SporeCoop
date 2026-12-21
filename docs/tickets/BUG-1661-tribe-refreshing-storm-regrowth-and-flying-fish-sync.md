---
id: BUG-1661
title: "Tribe: Refreshing Storm (53) tree fruit regrowth ignored by worldobj and Flying Fish (54) duplicates on Guest / culls on Host"
status: fixed
kind: desync
stage: Tribe
reported: 2026-12-09
source: Pass 3 exhaustive unhooked-actions census of 0x00DB9F90, 0x00B03310, 0x00DB3360, 0x00CD81F0, worldobj.cpp, effects.cpp
role: both
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: 5f9bef23, 81bb5617, 83de8e81, f9f4b22c, 67b50d7e
tests: tribe_coop, tribe_play, chaos_tribe, tests/tribe_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-1643
---

## Report
The two Tribe consequence abilities not covered by `BUG-1643` also have distinct synchronization defects:
1. **Refreshing Storm (`53`, `0x00DB9F90` -> `0x00DAE6C0` -> `0x00B03310`):** `0x00B03310` regrows fruit on up to 6 nearby trees by setting bits `0 -> 1` in `cTreeData+0x48/+0x4C` and restoring fruit scale `1.0f` (`0x00A88710`). `worldobj.cpp:238-242` (`tree_behind`: `(local & ~host) != 0`) only syncs fruit removal (`1 -> 0`) and completely ignores fruit regrowth (`0 -> 1`). Storm-regrown fruit on Host never appears on Guests and cannot be harvested by Guests.
2. **Flying Fish (`54`, `0x00DB3360` -> Swarm `0x3F370771` -> `TribeGame_GoalListener` `0x00CD81F0` msg `0x060C7AC7`):**
   - `effects.cpp` relays Swarm effect `0x3F370771` to Guests, causing Guest's own `0x00CD81F0` to handle `0x060C7AC7` and spawn duplicate local ghost fish bundles.
   - In Tribe Rivals, when Host's camera is far from Guest's village, Swarm particles for `0x3F370771` can be culled on Host so `0x060C7AC7` never fires on Host and zero real fish bundles spawn.
   - Both abilities also share `BUG-1643`'s Together-mode Guest chieftain/cooldown hijack.

## Root cause
- `mods/coop/worldobj.cpp:238-242` only checks `(local & ~host) != 0` instead of diffing `local != host` and restoring regrown fruit bits (`0 -> 1`).
- `mods/coop/effects.cpp` relays `0x3F370771` without suppressing Guest-side `0x060C7AC7` bundle spawns or ensuring Host spawns fish deterministically when off-camera.

## Fix
- Updated `tree_behind()` and `tree_apply()` in `mods/coop/worldobj.cpp` (`83de8e81`) to sync both fruit removal (`1 -> 0`) and Refreshing Storm regrowth (`0 -> 1`) via `SporeCoop::Tree_RegrowFruit` (`0x00B03310`, fixed to `thiscall` on `Flora*` in `67b50d7e`).
- Suppressed duplicate Guest-side Flying Fish (`0x060C7AC7`) bundle spawns in `h_TribeGoalListener` (`mods/coop/tribe_rivals.cpp`), and hooked `SporeCoop::BT_FlyingFish` (`0x00DB3360`, `h_BTFlyingFish`) + `flying_fish_host_tick()` in `mods/coop/tribe.cpp` (`5f9bef23`) to spawn fish bundles deterministically via `cBundleManager::CreateBundles` when off-camera Swarm particles cull on Host.
- Verification scope: `make test` + broad live SPORE-lab PASS (`out/lab/20261209-143934` `tribe_coop`, `tribe_play`, `chaos_tribe`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-143934 (tribe_coop, tribe_play, chaos_tribe).

## History
- 2026-12-09: opened from Pass 3 exhaustive unhooked-actions census.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
