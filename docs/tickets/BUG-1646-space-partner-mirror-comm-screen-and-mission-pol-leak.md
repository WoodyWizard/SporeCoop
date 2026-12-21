---
id: BUG-1646
title: "Space: native comm-screen actions on partner mirror empires burn money, steal stars, diverge relations, and leak mirror pol IDs"
status: fixed
kind: bug
stage: Space
reported: 2026-12-09
source: Pass 2 forensic audit of mods/coop/space_diplomacy.cpp, space_allies.cpp, spacecoop.cpp, space_rivals.cpp
role: both
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: 7b4224cd, ba7d9ab6, 30ad58c3, 476ccb62, b2d3e9d0
tests: space_coop, rivals_space, tests/space_tests.cpp, tests/space_rivals_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-0071, BUG-1635
---

## Report
Partner colonies are represented locally by synthetic mirror `cEmpire` objects (`space_allies.cpp`). Because native Space comm-screen actions and planetary superweapons are not intercepted on partner mirrors, interacting with a partner's mirror empire through Spore's native UI causes severe desyncs and resource loss in all directions (Host <-> Guest and Guest 1 <-> Guest 2):
1. **Give Gift (25k / 100k Sporebucks):** Burns Sporebucks into the void (draining shared treasury in Space Together, or burning own budget in Space Rivals without crediting the partner).
2. **Trade / Repair / Recharge (`cNPCStore`):** Selling spice creates money out of thin air without giving spice to the partner; buying tools, repairs, or energy pays into the void.
3. **Trade Route & Buy Star System:** Completely unblocked on all mirror stars in Together and all non-homeworld mirror stars in Rivals; buyer loses Sporebucks and steals the star locally while the real partner keeps it untouched, breaking mirroring permanently.
4. **Declare War / Form Alliance / Make Peace / Break Alliance:** In Space Rivals, mutates local `cRelationshipManager` and enemy/ally vectors without notifying the partner or updating F9 Rivals relations, and `space_allies::apply()` (`space_allies.cpp:1166`) never reverts it because `m.rel == m.rel_on`.
5. **Ask for Mission & Hire to Attack (BUG-0071-class leak):** Asking a partner's mirror empire for a mission is unblocked (`spacecoop.cpp:1746`, `space_allies.h:90-102`). Accepting/completing it broadcasts the sender's local synthetic `owner_pol = m.pol` over `K_MISSION_CLAIM` / `K_MISSION` / `K_ADV_MISSION` (`spacecoop.cpp:1925-1991`), which can collide with an unrelated real NPC empire on partners' machines and corrupt its missions!
6. **Planetary superweapons & conquest (Planet Buster, Fanatical Frenzy, Monolith, Staff of Life, city capture):** Only protected homeworlds in Space Rivals are blocked (`space_rivals.cpp:627-749`); non-homeworld partner colonies and NPC planets are destroyed/uplifted/conquered locally only.

## Root cause
- `mods/coop/space_diplomacy.cpp:538-590` lets native comm actions execute locally on `local_mirror(npc)` and skips syncing.
- `mods/coop/spacecoop.cpp:1746-1771, 1925-1991` has no `allies_mirror_pol(owner_pol)` guard on mission availability or mission sync messages.
- `mods/coop/space_rivals.cpp:679-713` only blocks `CaptureSystem` / `TransferStarOwnership` for protected homeworlds in Space Rivals.

## Fix
- Hooked `SporeCoop::SpaceComm_HandleAction` (`0x0102DF30`, `h_CommAction`) in `mods/coop/space_diplomacy.cpp` to block all native comm-screen actions on synthetic partner mirror empires (except dialog close `0x39A2E1BC`/`0xC049E8B5`), and blocked native `DeclareWar`/`DeclareAlliance`/`DeclarePeace`/`BreakAlliance` and `star_transfer_pre()` star captures on mirrors (`space_diplomacy.cpp`, `space_rivals.cpp`; capture order fixed in `b2d3e9d0`).
- Blocked all non-raid mission offers and mission sync broadcasts originating from synthetic partner mirror empires in `mods/coop/space_allies.h` (`should_block_ally_mission()`) and `mods/coop/spacecoop.cpp` (`h_HasMissionsAvail`, `h_SetState`).
- Replicated Planet Buster (`0x0668AF00`/`0x066605A6`) and Monolith (`0x0643D5CC`, `cSimulatorSpaceGame_StartMonolithUplift`) over `K_SUPERWEAPON` (`97`) in `mods/coop/spacecoop.cpp`.
- Switch: `diplomacy.mirror_comm_guard` (`mods/coop/space_diplomacy.cpp`, default on).
- Verification scope: New C++ unit test in `tests/space_tests.cpp` (`30ad58c3`) + `make test` + broad live SPORE-lab PASS (`out/lab/20261209-143934` `space_coop`; `145728` `rivals_space`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-143934 (space_coop), out/lab/20261209-145728 (rivals_space).

## History
- 2026-12-09: opened from Pass 2 forensic Space audit.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
