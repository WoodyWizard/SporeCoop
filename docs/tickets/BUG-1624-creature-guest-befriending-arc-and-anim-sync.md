---
id: BUG-1624
title: Creature stage guest befriending arc fills 2x too fast and prompt animations desync or get overwritten by host BT
status: fixed
kind: bug
stage: Creature
reported: 2026-12-03
source: Discord #bug-reports (hyhy7853, Creature stage befriending bug coop, v0.8.3 screenshot)
role: guest
versions: 0.8.3
fixed_in: unreleased
branch: main
commits: 1701a0e7
tests: npc_tests, creature_social_prompts, creature_social_meter, guest_befriend_creature
signature: Guest social arc 100% full at Impressing 50%; host BT MSG_NPC_ANIM stomps K_PROMPT animation on engaged proxy
switch: social.guest_sync_polish
docs: docs/re/creature.md
related: BUG-0464 BUG-0525 BUG-1561 BUG-1611
---

## Report
Discord `#bug-reports` (`hyhy7853`, v0.8.3): guests trying to befriend creatures in Creature stage see desynced/missing/delayed NPC animations and a progress bar that updates incorrectly (screenshot clearly shows the top social arc 100% full while the toast reports `Impressing: 50%` and `Answer it: 1/2`), making befriending unreliable for non-host players.

## Root cause
1. Disassembly of `SocialMeter_AddSegment` (`0x00E33A70`, `0xE33BE4..0xE33BF5`) shows it multiplies `frac` by the FULL arc span (`[edi+0x40] - [edi+0x3C] = 1.890 rad`), not half. `meter_push_arc()` (`mods/coop/social.cpp`) passed the unhalved `delta` to both `bar = 0` and `bar = 1`, filling the entire arc to 100% at `Impressing: 50%`.
2. Because the host has no native `SocialPropose` BT session for a guest's social game, the host's BT continues playing idle/wander/fidget animations and `BUG-0464` (`MSG_NPC_ANIM`, both `kind=0` events and `kind=1` snapshots) relays them plus the host's own `a_PlayReaction(c, p.anim)` to the guest proxy, double-triggering or overwriting the guest's `K_PROMPT` animation mid-performance.
3. On `K_PROMPT`, the guest called bare `CreaturePlayAnim` instead of `cCreatureBase::PlayAbility` (missing full social ability VFX/sound cues) and showed `"Answer it: 1/2"` without naming the social ability; `host_prompt_tick` called `game::stop(c)` 60x/s even when stationary, and `kPromptGreet = 2.0 s` / `kPromptNext = 1.5 s` made prompt pacing sluggish.

## Fix
- Added pure helpers `meter_bar_delta()`, `should_suppress_proxy_anim()`, and `social_kind_name()` in `mods/coop/social_logic.h` with unit tests in `tests/npc_tests.cpp`.
- Added `COOP_FIX("social.guest_sync_polish", "BUG-1624", ...)` in `mods/coop/social.cpp`:
  - Halved per-bar arc delta (`delta * 0.5f`) in `meter_push_arc()` so both converging bars reach 100% together at `target_frac == 1.0f`.
  - Exported `social::suppress_proxy_anim()` and checked it in `mods/coop/npc.cpp` (`MSG_NPC_ANIM` `kind=0` and `kind=1`) so host BT animations and duplicate relays never stomp the engaged social proxy on the guest.
  - Played `K_PROMPT` via `play_ability(px, ability_by_type(px, type))` with `CreaturePlayAnim` fallback, included the ability kind name (`Sing` / `Charm` / `Dance` / `Pose`) in `"Answer it: ..."`, tightened `kPromptGreet` (`1.4 s`) and `kPromptNext` (`0.9 s`), and limited host `game::stop(c)` to when the NPC is actually moving/drifting.

## Verification
- `make -j8 && make unit-cpp unit-lint` passed (`npc_tests` + `fixes` + `tickets.py check`).
- Wine lab `out/lab/20261203-172243` (`creature_social_prompts`, `creature_social_meter`, `guest_befriend_creature`): 3/3 PASS.
- no-fail-run: arc 2x overfill reproduced directly from player screenshot (`hyhy7853` on v0.8.3) and disassembly (`0xE33BE4`); half-span math and proxy anim isolation verified by `npc_tests` and live Wine lab `out/lab/20261203-172243`.
