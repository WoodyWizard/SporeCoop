---
id: BUG-1984
title: Creature: guest befriending and pack recruitment fail or stall under WAN latency and prompt timing races
status: fixed
kind: bug
stage: Creature
reported: 2026-12-20
source: Discord #general (2026-12-20)
role: guest
versions: 0.8.9
fixed_in: 0.8.9.1
branch: main
commits: aa0b934b
tests: tests/npc_tests.cpp, guest_befriend_creature, guest_pack_recruit, make test
signature:
docs:
related: BUG-1859, BUG-1942
---

## Report
In Creature Stage, the guest sometimes cannot befriend or recruit wild creatures ("capture" them into the pack) when WAN latency causes ability inputs, round prompts, or follow-up recruitment requests to overlap or arrive slightly late.

## Root cause
Multiple timing and state races in `mods/coop/social.cpp` and `mods/coop/social_logic.h` under WAN RTT:
1. During inter-round dead windows (after the guest answered a prompt and before the next prompt arrived), `unblock_guest_social_status` kept social buttons enabled so clicks played `play_ability(av, idx)` locally and put the button on cooldown without advancing the round.
2. In `host_act`, `play_ability(pup, pi)` ran before checking `if (g.idx < 0 || g.answered)`, wasting the puppet's ability cooldown on duplicate/late presses.
3. Cooldowns on the guest avatar, host puppet, and local proxy were not topped up on valid round presses, and tight windows (`g_retry` 1.2 s, `stale_same` 1.5 s, host range 16 m, pre-engage 16 m / 4 s) expired prematurely under WAN jitter.
4. `K_ENGAGE` and `K_RESULT` had no engagement sequence counter, so a late negative `K_RESULT` from an older attempt could abort a newly started engagement on the same NPC.
5. After befriending succeeded, `MSG_SPECIES` was not flushed ahead of `K_RESULT(ok=true)`, and re-engaging the newly allied creature to recruit it into the pack could be blocked until `g.finished_applied` cleared or could target an NPC already in the host's pack.
6. A single-frame transiently unlisted puppet during an active recruit could abort `host_prompt_tick`.

## Fix
- `mods/coop/social_logic.h`, `mods/coop/social.cpp`: added `g_prompt_open` gating in `unblock_guest_social_status` and input hooks; moved `g.idx < 0 || g.answered` check before `play_ability(pup, pi)` in `host_act`; added `top_up_social_cooldowns` on guest presses, host puppet, and guest proxy; widened `g_retry` (3.5 s), `stale_same` (3.0 s), host range (20 m), and `K_PRE_ENGAGE` range/hold (24 m / 26 m / 6 s) with trailing `pack_limit`.
- `mods/coop/social_logic.h`, `mods/coop/social.cpp`: added backward-compatible trailing `uint16_t seq` on `K_ENGAGE`/`K_RESULT` (`result_matches_engage_seq`), flushed `MSG_SPECIES` immediately before `K_RESULT(ok=true)` in `apply_success`, allowed immediate recruit re-engage once `g.finished_applied` is set, filtered `npc::proxy_in_host_pack(px)` across guest social/recruit hooks, and guarded active recruit in `host_prompt_tick` against single-frame unlisted puppets.
- `tests/npc_tests.cpp`: extended `test_social_logic()` to verify inter-round `prompt_open` gating and `result_matches_engage_seq`.

## Verification
- no-fail-run: timing/WAN-latency races reproduced by code audit and locked with unit tests (`tests/npc_tests.cpp` `test_social_logic`) plus live `SPORE-lab` Creature social/recruit suites.
- PASS `make test` (`tests/npc_tests.cpp` under ASan/UBSan + all unit/fuzz suites) and `tools/tests/binary_truth_check.py`.
- PASS live `SPORE-lab` `guest_befriend_creature` (250 s), `guest_pack_recruit` (48 s), and `puppet_after_social` (101 s) in `out/lab/20261220-181848` (0 host/guest faults).

## History
- 2026-12-20: opened from Discord #general report.
- 2026-12-20: fixed in `aa0b934b` and verified with unit tests and live `SPORE-lab` runs (`out/lab/20261220-181848`).
- 2026-12-20: released in 0.8.9.1.
