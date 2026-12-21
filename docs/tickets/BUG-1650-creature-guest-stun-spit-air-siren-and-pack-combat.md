---
id: BUG-1650
title: "Creature: PvP Charge Stun, Spit-interrupt, Air-Immunity, Pack Offense/Defense, and Siren Song fail for Guests"
status: fixed
kind: bug
stage: Creature
reported: 2026-12-09
source: Pass 1 & Pass 2 forensic audit of mods/coop/player_rules.cpp, npc.cpp, creature_hp.cpp
role: both
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: 385318f7, 9331a44f
tests: creature, guest_pack_recruit, rivals_creature, tests/creature_rivals_tests.cpp, tests/revive_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-0555
---

## Report
Six Creature Stage combat and ability mechanics work for Host -> Guest / Host -> World, but fail for Guest -> Host and Guest 1 <-> Guest 2:
1. **Charge Stun (`K_STUN_PLAYER`):** Host's Charge stuns Guests in Friendly Fire or Creature Rivals War, but Guest 1's Charge against Guest 2 (or Host) deals damage without stunning them.
2. **Spit-interrupts-Charge (`K_SPIT_PLAYER`) & NPC Spit stun visuals (`K_SPIT_NPC`):** Host's Spit cancels a charging Guest, but Guest 1's Spit never interrupts Guest 2's (or Host's) Charge; also Guest's `K_SPIT_NPC` calls `o_Stun` directly on Host without broadcasting `K_STUN_PROXY` back to Guests.
3. **Airborne Melee Immunity (`creature.air_immune`):** Host's melee attacks miss airborne Guests, but Guest 1's melee attacks hit jumping/gliding Guest 2 (and Host).
4. **Siren Song (`ability type 0x32`):** Works natively on Host to calm/charm nearby wild NPCs, but does nothing on Guests (never sent to Host).
5. **Guest recruited pack offensive attacks:** Host's recruited pack immediately attacks Host's target (`cPosseSimulator_Relay` `0xD52E40`), whereas a Guest's recruited pack never attacks the Guest's target offensively (only defends after the Guest gets hit back).
6. **Creature Rivals PvP pack defense (`pack_defend`):** When Guest 1 attacks Guest 2, Guest 2's recruited pack stands idle instead of defending Guest 2 (whereas Host <-> Guest triggers `pack_defend`).

## Root cause
- `mods/coop/player_rules.cpp:97-153, 280-327, 1089-1152`: Guest branches of `h_Stun` and `spit_after_hit` check only `npc::is_proxy`, ignoring player puppets (and `puppet_player` skips `id == 0`); `on_message` rejects `K_STUN_PLAYER`/`K_SPIT_PLAYER` from Guests with no Host apply/relay; `spit_rx` calls `o_Stun` directly without sending `K_STUN_PROXY`.
- `mods/coop/player_rules.cpp:194-220, 346-353` & `npc.cpp:4582-4597`: Guest `MSG_DAMAGE` leaves `d.ability = 0` and `d.attacker = 0xFFFF`, bypassing `guest_drops_air_hit()`.
- `mods/coop/player_rules.cpp:431, 1186`: `h_AbilityTick` and `K_ROAR` only check `kRoar` (`0x31`), ignoring Siren Song (`0x32`).
- `mods/coop/npc.cpp:858-886, 4427-4498`: `MSG_DAMAGE_REQ` / `MSG_DAMAGE` never send attack stimulus `0x10` to `from`'s `g_pack_owners`, and Guest 1 -> Guest 2 `MSG_DAMAGE` relay returns at line 4496 without calling `creature_hp::pack_defend()`.

## Fix
- Extended `puppet_player()` (including Host `id == 0`), `h_Stun`, `spit_after_hit()`, `spit_rx()`, and `on_message()` in `mods/coop/player_rules.cpp` so Guest PvP Charge Stun (`K_STUN_PLAYER`) and Spit-interrupt (`K_SPIT_PLAYER`) apply/relay via Host, and Guest `K_SPIT_NPC` broadcasts `K_STUN_PROXY` stun visuals back to Guests.
- Preserved `d.ability` and encoded PvP attacker ID (`0xFF00 | from`) in `mods/coop/npc.cpp` (`damage_filter()`, `on_message()`) so `guest_drops_air_hit()` enforces airborne melee immunity symmetrically for Guest PvP attacks.
- Relayed Guest Siren Song (`kSirenSong = 0x32`, using `SporeCoop::SirenSong_ClearAggro` `0x00D79FF0`) in `mods/coop/player_rules.cpp` (`h_AbilityTick`, `roar_one()`).
- Relayed Guest pack offensive attacks (`lo == 0x10`, `K_PACK_CMD = 14`, `relay_guest_pack_cmd()`) and triggered `creature_hp::pack_defend()` on Guest 1 -> Guest 2 PvP hits in `mods/coop/npc.cpp` and `mods/coop/player_rules.cpp`.
- Verification scope: `make test` + broad live SPORE-lab PASS (`out/lab/20261209-143934` `creature`; `144554` `guest_pack_recruit`, `rivals_creature`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-143934 (creature), out/lab/20261209-144554 (guest_pack_recruit, rivals_creature).

## History
- 2026-12-09: opened from Pass 1 and Pass 2 forensic Creature audits.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
