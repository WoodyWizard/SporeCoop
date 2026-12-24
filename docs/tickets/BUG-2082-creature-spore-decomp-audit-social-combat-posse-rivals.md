---
id: BUG-2082
title: creature: fix 13 Creature Stage bugs from spore-decomp audit (Social, Combat, Pack Isolation, Siren/Roar, Rivals Nests)
status: fixed
kind: bug
stage: Creature
reported: 2026-12-23
source: spore-decomp cross-audit (P0-08, P0-09, P0-10, P1-11..P1-20)
role: both
versions: 0.8.10.2
fixed_in: 0.8.11
branch: main
commits: e38b6ee7 aa5b479a
tests: make test, creature
signature:
docs:
related: BUG-1850
---

## Report
Cross-auditing Creature Stage against `spore-decomp` uncovered 13 confirmed bugs:
- `P0-08`, `P0-09`, `P0-10`: Herd checks in `social.cpp`, `IsAlliedWith` (`0x00C0EA30`) alliance parity, and `0x05120262` `StandardMessage` payload (`+0x08 = 1`).
- `P1-11` & `P1-12`: Guest `save_start()` in `creature_rivals.cpp` overwrote Guest's active `mpAvatarHerd` back to displaced wild species `orig_sp`; updating `cHerd+0xA4` left stale `cHerd+0x98` (`mOwnerSpeciesKey`), breaking `cNest::IsFriendlyNest` healing and `cDramaManager::OnTick`.
- `P1-13`: `social.cpp` read `cSpeciesProfile+0x400` (`capsInfos` hash-map garbage) instead of `cSpeciesArchetype+0x400` (`mNumKillsForExtinction`) and did not reset `rec[3]` on `event == 3`.
- `P1-14` & `P1-15`: Siren Song expired mid-social for Guests and lacked the 2x social multiplier (`0x01582F24`); carnivore/omnivore packmates hunted cautious (`rel == 1`) wild creatures while a Guest was socializing (`CanHunt`).
- `P1-16`: `SOCIAL_RESPOND_Tick` and `MATE_LEAD_Activate` iterated unisolated `GetPosseMembers()`, leaking Host social echoes and sprint cancels onto Guest/Rival packmates planet-wide.
- `P1-17`, `P1-18`, `P1-19`: Bleedout/wipe/proxy deaths passed `damageType = 0` (`kExplosive`, launching bodies skyward with explosive VFX) instead of `2` (`kMelee`); cone-splash (`effectType == 3`) passed `pAttacker == nullptr` and was dropped by `damage_filter`; poison DoT (`damageType == 7`) passed non-null `pAttacker` with `hit_ability_type() == 0`, defeating sneak/range exemptions.
- `P1-20`: Roar/Siren `roar_one` checked `vt[0x58]` (`IsPosse | IsAvatar`) instead of avatar-only `0x200u`, while Host `o_AbilityTick` and `siren_on_guest` lacked Creature Rivals War/Peace and Together-pack filters.

## Root cause
Creature AI/social/combat hooks relied on inferred struct layouts and missed retail `cCreatureBase`/`cNest`/BT posse iteration rules.

## Fix
1. Wave 1 (`e38b6ee7`): Fixed `social.cpp` herd matching (`P0-08`), hooked `IsAlliedWith` (`0x00C0EA30`, `P0-09`), and constructed proper `StandardMessage` with `+0x08 = 1` for `0x05120262` (`P0-10`).
2. Wave 2 (`aa5b479a`):
   - Fixed Guest `save_start()` avatar herd preservation, mirrored `mOwnerSpeciesKey` (`+0x98..+0xA0`), and hooked `cNest::IsFriendlyNest` (`H->rebase(0x00C6ABF0u)`) in `mods/coop/creature_rivals.cpp` (`P1-11`, `P1-12`).
   - Resolved `cSpeciesArchetype+0x400` via `cHerd+0x88` (default 3) and zeroed `rec[3]` on `event == 3` in `mods/coop/social.cpp` (`P1-13`).
   - Preserved Siren Song timer during Guest social + applied `2.0x` multiplier (`H->rebase(0x01582F24u)`) in `social.cpp` and hooked `CanHunt` (`H->rebase(0x00C03010u)`) (`P1-14`, `P1-15`).
   - Hooked `SOCIAL_RESPOND` (`0x00D9C060`, `0x00D9C100`) and `MATE_LEAD_Activate` (`0x00D6D360`) wrapped in `with_host_posse_only` (`P1-16`).
   - Changed `damageType = 0 -> 2` in `revive.cpp`, `npc.cpp`, and `coop_cmds.cpp` (`P1-17`); exposed `player_rules::hit_attacker()` for cone-splash (`P1-18`); exempted `type == 7` poison DoT (`P1-19`); fixed Roar/Siren avatar-only check and Rivals filters in `player_rules.cpp` (`P1-20`).
   - Added unit tests in `tests/creature_rivals_tests.cpp`, `tests/social_tests.cpp`, and `tests/npc_tests.cpp`.

## Verification
PASS: `make test` (all 10 suites) and live 2-instance lab run `out/lab/20261223-203616` (`creature` PASS in 124 s, 0 faults).
no-fail-run: engine audit fixes verified against retail EP1 disassembly, unit tests, and live `creature` run `out/lab/20261223-203616`.

## History
- 2026-12-23: identified via spore-decomp audit and fixed in `e38b6ee7` (Wave 1) and `aa5b479a` (Wave 2).
- 2026-12-23: released in 0.8.11.
