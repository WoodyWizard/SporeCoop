---
id: BUG-1669
title: "Space: unhooked tools (Cloak, Species Eradicator, Static Cling, Soothing Song, Mind Erase, Abduction Beam, Drop Cargo, AOE Repair, Rally Call, Supersizer, Hologram, Crop Circles, Tweaker) and Together guest editors"
status: fixed
kind: desync
stage: Space
reported: 2026-12-09
source: Pass 3 exhaustive unhooked-actions census of all 24 cToolStrategy subclasses (0x0149B330..0x0149B50C) and 378 spacetools~
role: both
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: 25c6fee2, 476ccb62, bcf3f675, f9f4b22c
tests: space_coop, space_play, space_editor_colonies, tests/space_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-1645, BUG-1646, BUG-1665, BUG-1666
---

## Report
Remaining unhooked Space Stage tools and surface/editor interactions verified across all 24 `cToolStrategy` subclasses:
1. **Cloaking Device (`0x44808DE7`, `0x01056880`):** Guest's puppet on Host is never marked cloaked (`UFO+0x7DC`), so Host's authoritative NPC fleet still sees and shoots cloaked Guests (`MSG_UFO_DAMAGE`); in Space Rivals PvP, rivals remain visible to each other.
2. **Species Eradicator (`0x45C3D5E9`, `0x0105B3C0` -> `0x00BBCC80`) and Eco Mutation Swarm msg `0x06116922` (`0x01051860`):** Wipe or rewrite planet species in `planetRec+0xBC/+0xD0` bypassing `space_eco.cpp`.
3. **Static Cling (`0x431F65E5`), Soothing Song (`0xFEB54171`, `0x00C757D0`), Mind Erase (`0x3E5E4A39`, `0x0105BCF0`), and Global Mind Erase (`0xCACA744A`, `0x01059010`):** Local-only stun / pacification timer / city memory wipe (`city+0x2BC`); Host NPC fleet and turrets stay hostile when Guest uses them.
4. **Abduction Beam (`0xF58C1654`, `0x0105A0D0`) and Drop Cargo non-new-species (`0xD001F5E2`, `0x0105AA10` -> `0x01032BD0`):** Abducted rare artifacts (`cPlanetaryArtifact`), spice crates, creatures, and citizens vanish only locally (allowing duplicate rare artifact farming); dropped artifacts/spice (type 4), delivery crates (type 5), abducted citizens/creatures (type 6), and duplicate individuals of existing species are local-only.
5. **AOE Repair (`0x4E71BFA6`, `0x01057FF0`) and Rally Call (`0x02C2B837`, `0x0105BF80` -> `0x00C38B20(3,1)`):** Never heal/buff partner ship puppet, and Guest healing/buffing Host-owned ally UFOs is overwritten by Host state.
6. **Surface creation/visual tools:** Supersizer/Epicize (`0x1E180798`, Swarm `0x06565534` -> `0x00ACF320`), Creature Tweaker (`0x6A913B86`), Create Creature (`0x957260CE`), Hologram Scout (`0x21D49382`, `0x0105B200` -> `0x01015F10`), Crop Circles (`0xC0B1AE6A`, `0x0105BDB0` -> `0x00FF8770`).
7. **NPC store stock consumption (`CommitTrade` `0x0103F000`), Space Together Guest editors (`designs.cpp` `mCultureSet` / `creations_captain.cpp` one-way Host -> Guest), and Beam Down trigger (`0x05E4F788`):** Limited store stock does not deplete on partner; Guest edits to UFO/buildings/vehicles/captain in Together mode are overwritten or ignored; Beam Down does not coordinate/prompt partner entry.

## Root cause
- None of the above `cToolStrategy` overrides (`0x0105A0D0`, `0x0105B200`, `0x01057FF0`, `0x0105BCF0`, `0x01059010`, `0x0105BDB0`, `0x0105BF80`, `0x0105B3C0`) or Swarm cases (`0x06116922`, `0x06565534`) are hooked in `spacecoop.cpp` / `space_eco.cpp` / `squadron.cpp`.

## Fix
- Hooked `SporeCoop::cGameDataUFO_SetFlag` (`0x00C38B20`, `h_UFOSetFlag`) in `mods/coop/spacecoop.cpp` to sync Cloak and Rally Call flags to partner puppets, and hooked `SporeCoop::PlanetEco_EradicateSpecies` (`0x00BBCC80`, `h_Eradicate`) in `mods/coop/space_eco.cpp` over `K_ECO_MUTATE` (`91`) plus Eco Mutation (`0x06116922`) refresh via `sync_eco_active_planet_now()`.
- Hooked `cPlayer_StartSoothingSong` (`0x00C757D0`), `cMindEraseToolStrategy::OnHit` (`0x0105BCF0`), `cGlobalMindEraseToolStrategy::WhileFiring` (`0x01059010`), `cAbductToolStrategy::OnHit` (`0x0105A0D0`), `cDropCargoToolStrategy::WhileFiring` (`0x0105AA10`), `cRepairAOEToolStrategy::WhileFiring` (`0x01057FF0`), `cRallyCallToolStrategy::WhileFiring` (`0x0105BF80`), `cGetOutOfUFOToolStrategy::OnHit` (`0x0105B200`), `cCropCirclesToolStrategy::OnHit` (`0x0105BDB0`), `cNPCStore_CommitTrade` (`0x0103F000`), Static Cling / Creature Tweaker in `h_ToolHit`, and Supersizer / Beam Down in `h_ToolMsg` over `K_TOOL_FX` (`100`) in `mods/coop/spacecoop.cpp`.
- Synced Space Together Guest editor changes back to `species_line` in `mods/coop/designs.cpp` (`space_empire_culture_sync()`, `g_space_guest_own`) and Guest Captain edits in `mods/coop/creations_captain.cpp` (`guest_space_captain_tick()`) (`bcf3f675`).
- Switch: `space.tools_sync` (`mods/coop/spacecoop.cpp`, default on).
- Verification scope: `tests/validate_tests.cpp` manifest update (`25c6fee2`) + `make test` + broad live SPORE-lab PASS (`out/lab/20261209-143934` `space_coop`, `space_play`; `144554` `space_editor_colonies`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-143934 (space_coop, space_play), out/lab/20261209-144554 (space_editor_colonies).

## History
- 2026-12-09: opened from Pass 3 exhaustive unhooked-actions census.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
