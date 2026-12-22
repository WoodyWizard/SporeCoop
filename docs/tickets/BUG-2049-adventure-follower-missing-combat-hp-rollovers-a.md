---
id: BUG-2049
title: "Adventure: Follower missing combat HP rollovers, Act timer sync, Defeat fail reason, and Talk-To NPC speech bubbles"
status: fixed
kind: bug
stage: Adventure
reported: 2026-12-22
source: UI audit + binary census
role: Guest
versions: 0.8.9.1
fixed_in: 0.8.9.1
branch: main
commits: a454c512 f13fbbbf
tests: coop_adventure_shared.py, coop_adventure_enemies.py, adventure_tests.cpp
signature:
docs:
related: BUG-1474, BUG-1670, BUG-1816
---

## Report
In Galactic Adventures Play mode, Followers (Guests) were missing four native UI elements:
1. Hitting paired enemies or seeing their HP drop in combat did not show native floating HP rollover bars (`Rollover_ComputeParam` + `ShowRolloverForDuration`).
2. Timed Acts drifted out of sync with the Leader's Act countdown/elapsed clock (`pm+0xBC`, `pm+0xC0`) or could locally expire via `CompleteAct`, and the top-left Act clock was not refreshed.
3. On Adventure Defeat (`state == 6`), the Defeat banner lacked the Leader's exact failure reason (`pm+0xB0`, e.g. timeout vs impossible goal vs captain death).
4. Authored Talk-To NPC story speech dialog bubbles (`Scenario_ShowTalkBubble 0x00F0A5A0`) triggered by one player did not appear on teammates' screens.

## Root cause
Follower `damage_filter` intercepted hits before Spore's rollover path; `K_TIME_SYNC` did not transmit Leader `pm+0xBC`/`pm+0xC0` or refresh `[cScenarioUI+0x148]` (`ScenarioUI_UpdateTimer 0x00E16A50`); `K_OUTCOME` did not transmit `pm+0xB0` (`ScenarioPlay_SetFailReason 0x00F1B520`); and `Scenario_ShowTalkBubble` was not hooked/replayed across peers.

## Fix
Added `adventure.hud_and_dialog_sync` (`BUG-2049`, default `true`) in `mods/coop/adventure.cpp` with binary-verified symbols `Rollover_ComputeParam` (`0x00B686E0`), `ShowRolloverForDuration` (`0x00B69A30`), `ScenarioPlay_SetFailReason` (`0x00F1B520`), `ScenarioUI_UpdateTimer` (`0x00E16A50`, called on `goals_ui = [cScenarioUI+0x148]` with `[goals_ui+0x24]` readability guard per `0x00F197D9`), and `Scenario_ShowTalkBubble` (`0x00F0A5A0`):
- Triggered native floating HP rollovers on Follower forwarded hits (`damage_filter`) and paired actor HP drops (`AdvJobKind::ShowRollover` outside Present).
- Blocked premature local timeout `CompleteAct` on Followers (`h_CompleteAct`), appended an optional 8-byte `(act_timer_ms, elapsed_ms)` tail to `ext::K_TIME_SYNC` (1 Hz unreliable + reliable on `K_HELLO`), clamped active timed acts to `>= 1000 ms`, and refreshed the clock via `ScenarioUI_UpdateTimer(goals_ui, 1)`.
- Appended an optional 4-byte `fail_reason` tail to `K_OUTCOME` when `state == 6` and invoked `ScenarioPlay_SetFailReason` before `o_SetState(pm, 6)`.
- Hooked `Scenario_ShowTalkBubble` under `CALL_GUARD("adventure.applying_talk", g_applying_talk)` and relayed sub-op `kAbTalkBubble = 10` on `ext::K_ABILITY_FX` (silently ignored by older peers).
- Disable switch: `coop.fix adventure.hud_and_dialog_sync off`.

## Verification
- Unit tests (`tests/adventure_tests.cpp` under ASan/UBSan): verifies Act timer clamp (`>= 1000 ms` on timed acts, `0` on untimed), `K_TIME_SYNC` 8-byte timer tail, `K_OUTCOME` 4-byte `fail_reason` tail + legacy 21-byte compat, and legacy `AbilityFx::read` rejection of `kAbTalkBubble`.
- Live `SPORE-lab` verification (lane 7, 0 faults on Host & Guest): `coop_adventure_shared.py` and `coop_adventure_enemies.py` (`time=33` live timer syncs, forwarded guest combat hit + rollover, 56 paired creatures) both `RESULT: OK`.
- no-fail-run: missing GA Follower UI elements identified by binary audit (`0x00E16A50` / `0x00F1B520` / `0x00F0A5A0`); legacy behavior preserved behind `coop.fix adventure.hud_and_dialog_sync off`.

## History
- 2026-12-22: opened and fixed (`adventure.hud_and_dialog_sync`).
