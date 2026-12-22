---
id: BUG-2030
title: Tribe: fix 5-8s death sync lag and enemy hut 1/6 vs 0/6 pop desync, stop upbeat tracks on Tribal defeat, deduplicate TribeStage_AddGoalProgress and clarify baby quota toast
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-22
source: YouTube stream KxAADnVfWVk audit (2026-12-21)
role: both
versions: 0.8.8.7, 0.8.9
fixed_in: 0.8.10
branch: main
commits: 76a25883
tests: tests/tribe_tests.cpp, rivals_tribe_pop_cap, rivals_tribe_polish
switch: none (death sync, defeat audio stop and AddGoalProgress dedup)
signature:
docs:
related:
---

## Report
In Tribal Stage co-op:
1. Citizen deaths took 5-8 seconds to reflect on Guests, and defeated enemy village huts showed `1/6` population instead of `0/6` on Guests while the dying villager lingered.
2. Upbeat Tribal combat/hunt theme, fire-pit party, and social performance music kept playing over the Tribal defeat screen.
3. Conquering or allying an NPC village in Together mode could double-credit the Tribal goal bar (`TribeStage_AddGoalProgress`).
4. The Together baby quota refusal toast gave no exact counts, and the Tribe Rivals Creature draft payout notice was unlocalized English.

## Root cause
Observed via `SporeApp.exe` disassembly and code inspection:
1. `host_tick` (`mods/coop/tribe_host.cpp`) sent `e.body ? 0.f : game::health(e.c)` on an unreliable 120 ms cadence without checking `game::is_dead(e.c)` or pushing death edges reliably. On Guests (`mods/coop/tribe_mirrors.cpp`), because mirror BTs do not run, neither `BT_CitizenDeathEnter` (`0x00DA78C0`) nor `BT_CitizenKnockoutEnter` (`0x00DB1A30`) removed `c + 0xC0` from `mt + 0x354` (`mSelectableMembers`, read by `cTribe_UpCount` `0x00C8F500`) until `g.body` arrived 5-8 s later, and `mirror_step` kept steering dead mirrors while `!g.body`.
2. `gameover_host_tick` and `gameover_pause` (`mods/coop/tribe.cpp`) paused gameplay on defeat (`kGoTribeOut` / `kGoHutDown`) without stopping active Host/Guest theme, fire-pit party, or social performance audio.
3. `TribeStage_AddGoalProgress` (`0x00CDB520`, verified `thiscall(stage, int kind, cTribe*) ret 8`) pushes 16-byte `tTribeGoalData` entries `{vt 0x01477434, kind, tribe*, processed}` to `stage + 0x40` (`mGoalProgressHistory`) without checking for duplicate `tribe*`, and `host_command` queued `wsync::goal_target(v)` even for already-credited villages.
4. `together_baby_quota_allows` (`mods/coop/tribe.cpp`) displayed a generic quota string without `owned/quota` or reserved slot counts, and `mods/coop/tribe_rivals.cpp` constructed `"Creature draft payout: +N food!"` without `i18n::tr`.

## Fix
- `mods/coop/tribe_host.cpp` & `mods/coop/tribe_mirrors.cpp`:
  - Send `(e.body || game::is_dead(e.c)) ? 0.f : game::health(e.c)` in `host_tick`, bypass the 120 ms wait on newly detected deaths, and send chunks containing a death edge reliably.
  - On Guest `ko == Ko::Death`, immediately remove `(uint8_t*)c + 0xC0` from `mt + 0x354` (`mSelectableMembers`), clear `c + 0x12C` (`IsSelected`), call `game::stop(c)` once, and keep dead mirrors still (skip `mirror_step`) even while `!g.body`.
- `mods/coop/tribe_anims.cpp` & `mods/coop/tribe.cpp`:
  - Add `defeat_audio_host_stop()` (`host_emit_theme_stops()`, `host_emit_party_stops()`, `social_audio_end()`) called from `gameover_host_tick` on `kGoTribeOut || kGoHutDown`, and `defeat_audio_guest_stop()` called from `gameover_pause(true, ...)` (and reason escalation) whenever `g_go_why != kGoHostPaused`.
- `mods/coop/tribe_logic.h`, `mods/coop/tribe.cpp`, `mods/coop/tribe_host.cpp`, `mods/coop/tribe_rivals.cpp`:
  - Add `GoalProgressEntry32` / `goal_history_has_tribe` and `goal_progress_already_credited(stage, tribe)`.
  - Deduplicate `TribeStage_AddGoalProgress` in the existing `h_StageAddGoal` hook (`mods/coop/tribe_rivals.cpp`) for Together mode when `tribe != nullptr` is already present in `stage + 0x40`, and skip `wsync::goal_target(v)` in `tribe_host.cpp` when already credited.
- `mods/coop/tribe.cpp` & `mods/coop/tribe_rivals.cpp`:
  - Add `check_together_baby_quota` in `tribe_logic.h` and format the quota toast with `i18n::tr("Tribe quota: you own %d/%d, %d slot(s) reserved for teammates")`.
  - Wrap `"Creature draft payout: +%d food!"` in `i18n::tr(...)` in `tribe_rivals.cpp`.
- `tests/tribe_tests.cpp`:
  - Add unit tests for `goal_history_has_tribe` and `check_together_baby_quota`.

## Verification
no-fail-run: live YouTube stream KxAADnVfWVk (02:07:08, 02:12:36, 02:14:05, 02:19:26, 02:42:50) + SporeApp.exe disassembly (`0xC8F500`, `0xCDB520`)
- Host `make test HOSTCXX=clang++` (10/10 parts incl. `tribe_tests`): PASS
- Live SPORE-lab PASS: `20261222-125529` (`rivals_tribe_pop_cap`, `rivals_tribe_polish`, `tribe_tools_all`)

## History
- 2026-12-22: opened.
- 2026-12-22: fixed in 76a25883; verified via `make test HOSTCXX=clang++` and live SPORE-lab (`20261222-125529`, `20261222-130347`, `20261222-130733`).
