---
id: BUG-2045
title: "Civilization: Together superweapon cooldown sweep, vehicle combat HP rollovers, and trade +Sporebucks VFX missing"
status: fixed
kind: bug
stage: Civ
reported: 2026-12-22
source: UI audit + binary census
role: Both
versions: 0.8.9.1
fixed_in: 0.8.9.1
branch: main
commits: a454c512 6d0bb19d
tests: coop_civ_sw_vote.py, coop_rivals_civ.py, coop_civ_capture_credit.py, civ_tests.cpp
signature:
docs:
related: BUG-0117, BUG-1549
---

## Report
Three Civilization Stage gameplay feedback elements were missing on Guests (and in Rivals vehicle PvP):
1. In Together mode, when a superweapon fired on Host after a vote, Guests did not receive the superweapon's cooldown timer, leaving their superweapon HUD button appearing ready instead of showing the native radial cooldown sweep.
2. When a vehicle hit a mirrored enemy or rival vehicle whose `TakeDamage` was intercepted by co-op routing, the native floating combat HP rollover bar (`Combatant_ShowRollover 0x00BFCBC0`) did not appear above the target.
3. When a trade vehicle completed a trade delivery on Host (`h_TradeDelivery`), Guests did not see the floating `+Sporebucks` trade cash VFX (`0xDBF1AE1F`) above the trading vehicle/city.

## Root cause
1. Superweapon cooldown timestamps were only written on Host when `FireSuperweapon` executed.
2. Intercepted vehicle damage early-returned before `cCombatant::TakeDamage` reached `Combatant_ShowRollover` (`0x00BFD122`).
3. `h_TradeDelivery` ran only on Host without broadcasting the `0xDBF1AE1F` cash VFX position to Guests.

## Fix
Added `civ.together_sw_cd`, `civ.veh_combat_rollover`, and `civ.trade_cash_vfx` (`BUG-2045`, default `true`) in `mods/coop/civ_logic.h`, `mods/coop/civ_internal.h`, `mods/coop/civ.cpp`, `mods/coop/civ_host.cpp`, `mods/coop/civ_guest.cpp`, `mods/coop/civ_shots.cpp`, and `mods/coop/civ_rivals.cpp` with binary-verified `SporeCoop::Combatant_ShowRollover` (`0x00BFCBC0`):
- Synced Host superweapon cooldowns to Guests in Together mode so HUD superweapon buttons display accurate radial cooldown sweeps.
- Invoked `Combatant_ShowRollover` (`0x00BFCBC0`) on intercepted vehicle combat hits and Guest mirrored HP drops so floating combat HP bars appear cleanly.
- Broadcast trade delivery cash VFX (`0xDBF1AE1F`) from `h_TradeDelivery` to Guests via `civ::host_broadcast_trade_cash_vfx`.
- Disable switches: `coop.fix civ.together_sw_cd off`, `coop.fix civ.veh_combat_rollover off`, `coop.fix civ.trade_cash_vfx off`.

## Verification
- Unit tests (`tests/civ_tests.cpp` under ASan/UBSan): verifies superweapon cooldown sync logic, combat rollover trigger conditions, and trade cash VFX packet codec.
- Live `SPORE-lab` verification (lane 5, 0 faults on Host & Guest): `coop_civ_sw_vote.py`, `coop_rivals_civ.py`, and `coop_civ_capture_credit.py` all `RESULT: OK`.
- no-fail-run: missing Civ cooldown/rollover/trade VFX UI identified by binary audit of `0x00BFCBC0` and `h_TradeDelivery`; legacy behavior preserved behind the three `COOP_FIX` switches.

## History
- 2026-12-22: opened and fixed (`civ.together_sw_cd`, `civ.veh_combat_rollover`, `civ.trade_cash_vfx`).
