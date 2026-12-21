---
id: BUG-1659
title: "Creature: Guest Play Fetch, Play/Hug Packmate, non-combat pack commands, Together nest migration, and Guest mating reaction"
status: fixed
kind: desync
stage: Creature
reported: 2026-12-09
source: Pass 3 exhaustive unhooked-actions census of CreatureClickObject (0x00D32FD0), 0x00D40C70, 0x00D52E40, 0x00D8ECB0
role: guest
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: 87a24c3f, 9331a44f
tests: creature, guest_pack_recruit, guest_befriend_creature, tests/creature_rivals_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-1650, BUG-1652, BUG-1305
---

## Report
Five Creature Stage interactions are unhooked or Host-only:
1. **Play Fetch (`case 0x0C`, `hi=0x40000`, BT `0x039F6486`) and Play/Hug Packmate (`case 0x0A`, `hi=0x40000000`, BT `0x13FEFCA7`):** `social.cpp:413` (`h_Post`) only forwards `lo & 0x10000`. Guests clicking a packmate/ally to play fetch or play/hug only post to local AI-less proxies; on Host the packmate never reacts.
2. **Non-combat Guest pack commands (`cPosseSimulator_Relay` `0x00D52E40` & rally/drop hotkey input `0x21` / msg `0x03C7560D` `hi=0x40000`):** Guest's pack members on Host never receive `0x10000` (physically join Guest's social dance/song), `0x20000`/`0x40000` (eat/follow), or `hi=0x40000` (pack rally/drop).
3. **Together-mode nest migration (`CreatureGame_JoinNestHerd` `0x00D40C70` & `PlaySpeciesMigrate` `0x00D40E20`):** Completely unhooked in Together mode (extends `BUG-1652` #1 which only tracked Rivals). Migrating to a new nest via nest click (`0x00D2EDA0`), `NestTick`, Claim Nest BT (`0x00D8D270`), or `BT_MateTick` diverges Host and Guests' `avatar_herd` (wrong respawn point, wrong nest regen zone `+0xFB8`, wrong mating nest and family eggs).
4. **Guest mating call (`0x10`, `BT_MatingCallTick` `0x00D8ECB0`):** `guest_mating.cpp` opens the Editor locally for Guests, but Host's nest mate never shows hearts/approaches Guest's puppet, lays an egg, or spawns a baby on Host.

## Root cause
- `social.cpp:413` filters stimuli narrowly to `lo & 0x10000`.
- `0x00D40C70` / `0x00D40E20` and `0x00D8ECB0` are unhooked.
- `0x00D35190` (`0x03C7560D`) has no Guest -> Host pack relay.

## Fix
- Relayed Guest Play Fetch (`hi=0x40000`) and Play/Hug Packmate (`hi=0x40000000`) via `K_INTERACT = 9` in `mods/coop/social.cpp` (`h_Post`, `on_message()`).
- Relayed non-combat Guest pack commands from `h_PosseRelay` (social `0x10000`, eat `0x20000`, follow `0x40000`/`1`, rally/drop) via `K_PACK_CMD = 14` to `npc::relay_guest_pack_cmd()` in `mods/coop/npc.cpp` and `mods/coop/player_rules.cpp` (`385318f7`).
- Hooked `SporeCoop::CreatureGame_JoinNestHerd` (`0x00D40C70`, `h_JoinNestHerd`) and `SporeCoop::BT_MatingCallTick` (`0x00D8ECB0`, `h_MatingCallTick`) in `mods/coop/nest.cpp` to sync Together-mode nest migration (`kKindMigrate = 2`) and Guest mating call heart/stimulus reaction on Host's nest mate (`kKindMateCall = 3`).
- Verification scope: `make test` + broad live SPORE-lab PASS (`out/lab/20261209-143934` `creature`; `144554` `guest_pack_recruit`, `guest_befriend_creature`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-143934 (creature), out/lab/20261209-144554 (guest_pack_recruit, guest_befriend_creature).

## History
- 2026-12-09: opened from Pass 3 exhaustive unhooked-actions census.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
