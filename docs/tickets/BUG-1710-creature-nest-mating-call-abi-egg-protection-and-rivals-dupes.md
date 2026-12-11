---
id: BUG-1710
title: "Creature Nest & Mating: h_MatingCallTick state[1] ABI bug, 3-4p mate sender, guest egg protection/restore, Rivals duplicate eggs, and fallback mate softlock"
status: fixed
kind: bug
stage: Creature
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, Early Stages (Cell, Creature, Tribe), Wave 1 + Wave 2 Verified)
role: both
versions: 0.8.7.2
fixed_in: 0.8.7.3
branch: main
commits: 3ac8524b
tests: make test, creature_revive, rivals_creature, rivals_editor_drama
switch:
signature:
docs:
related: BUG-1652, BUG-1659, BUG-1685
---

## Report
1. **[HIGH - NATIVE ABI / FLOOD] `CRE-03` (`mods/coop/nest.cpp:187-201`, `h_MatingCallTick`):** Gates sending `kKindMateCall` on `state && state[1] == 0`. Verified via `objdump` on `BT_MatingCallEnter` (`0x00D8F90F`) and `BT_MatingCallTick` (`0x00D8ECDD`): `state[1]` (`[esi+0x4]`) is the creature's mouth/sing rigblock capability ID (constant throughout the call), while `state[0]` (`[esi]`) is the phase (`0` -> start, writing `state[0] = 1` at `0x00D8F0B3`). Non-zero mouth IDs never send `kKindMateCall` (breaking `BUG-1659`); mouth ID `0` floods Host with ~60 reliable `MSG_NEST` packets/sec and ~300 `BT_PostStimulus` calls per mating call.
2. **[HIGH - EGG DESYNC / BYPASS] `CRE-10` (`mods/coop/nest.cpp:123-141, 657-668`):** `h_SetState` (`:129`) only blocks eating protected rival eggs on Host (`is_host()`), allowing Guests to eat Neutral/Allied rival eggs (or Together family eggs) locally for food. When Host refuses `kKindEat` and sends a snapshot with `e.state == 6`, `on_snapshot` (`:663`) only acts on `e.state == 3 || e.state == 4`, leaving the egg permanently broken on Guest while whole on Host.
3. **[MEDIUM - 3-4P WRONG TARGET] `CRE-24` (`mods/coop/nest.cpp:864-872`):** `kKindMateCall` breaks on the first puppet in `game::puppets()` within 20 m of `pos` instead of resolving `from`'s puppet, making Host's mate walk to Guest 2 when Guest 1 calls a mate.
4. **[MEDIUM - RIVALS DUPLICATE EGGS] `CRE-25` (`mods/coop/nest.cpp:247, 501, 646`):** Host sets `e.family` only for Host's own nest (`herd+0x84 == 1`), so Guest's rival nest eggs arrive with `e.family == false`. On Guest, perspective swap sets `+0x84 == 1` on Guest's nest (laying local eggs), while `on_snapshot` (`:646`) skips `own_family_egg(e)` because `e.family == false`, spawning duplicate mirror eggs on top of Guest's own eggs.
5. **[LOW - FALLBACK MATING SOFTLOCK] `CRE-15` (`mods/coop/guest_mating.cpp:56, 63-65`, `mods/coop/modes.cpp:149`):** Verified via `objdump` on `0x00D52776..0x00D528B8` and `0x00D4B2A0`: `cDramaManager` searches `avatar_herd()` for `mpMate` without rejecting `game::is_puppet(c)`. While normal puppets spawn in a dedicated herd (`modes.cpp:147`), if `game::create_herd()` fails and `modes.cpp:149` falls back to `avatar_herd()`, `cDramaManager` can pick the partner puppet as `mpMate`, softlocking mating on both Guest (`!npc::is_proxy(mate)`) and Host (`role != Client`).

## Root cause
Misread `BT_MatingCallTick` state struct offset (`state[1]` vs `state[0]`), Host-only guards in `nest.cpp`, and missing `is_puppet` exclusion in mate selection fallback.

## Fix
- Change `state[1] == 0` to `state[0] == 0` at `nest.cpp:191` and add a local send cooldown (e.g. 1.0 s).
- Block `state == 4` on Guests in `h_SetState` for protected rival / Together family eggs, and restore/recreate the mirror egg in `on_snapshot` when `m.state == 4` while Host reports `e.state == 5 || e.state == 6`.
- Add `puppet_of(uint8_t)` to `nest::Ctx` and resolve `from`'s puppet directly in `kKindMateCall`.
- Set `kFamilyBit` per recipient in `nest.cpp:501` when `creature_rivals::active() && creature_rivals::herd_owner(herd) == p.id`.
- Hook `0x00D4B2A0` (mate candidate predicate) to reject `game::is_puppet(c)` on both roles, and accept `game::is_puppet(mate)` in `guest_mating_tick()` as defense-in-depth.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (creature_revive, rivals_creature, rivals_editor_drama (20261210-200837), 0 faults).
- Unit tests in `tests/nest_tests.cpp` and `tests/creature_rivals_tests.cpp`.
- SPORE-lab: `creature_mating`, `rivals_creature`.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
