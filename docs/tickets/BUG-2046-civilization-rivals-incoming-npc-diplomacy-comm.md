---
id: BUG-2046
title: "Civilization: Rivals incoming NPC diplomacy comm alerts and Guest planet-won UI missing"
status: fixed
kind: bug
stage: Civ
reported: 2026-12-22
source: UI audit + binary census
role: Guest
versions: 0.8.9.1
fixed_in: 0.8.9.1
branch: main
commits: a454c512 6d0bb19d
tests: coop_rivals_civ.py, civ_rivals_tests.cpp, civ_tests.cpp
signature:
docs:
related: BUG-1549, BUG-1612, BUG-2033
---

## Report
Two Civilization Stage notification and end-of-stage UI gaps affected Guests:
1. In Civ Rivals, when an NPC nation declared war, changed stance, or sent an incoming diplomacy transmission (`CreateCivCommEvent 0x00AEB1C0`) to a Guest's taken-over nation on the Host, the Guest never received the incoming comm alert on their HUD.
2. When the planet was won / conquered on Host in Together mode, Guests could miss the end-of-stage planet-won HUD prompt/feedback.

## Root cause
1. NPC AI diplomacy logic runs solely on Host and invokes `Simulator::cCommManager::CreateCivCommEvent` (`0x00AEB1C0`) only on the Host's `cCommManager`, never relaying events whose target political ID belongs to a Guest's rival nation.
2. Planet conquest victory UI state was triggered on Host without mirroring the planet-won HUD trigger cleanly to Guests.

## Fix
Added `civ.rivals_npc_comm_alerts` and `civ.guest_planet_won_ui` (`BUG-2046`, default `true`) in `mods/coop/civ_logic.h`, `mods/coop/civ_rivals.cpp`, `mods/coop/civ_host.cpp`, `mods/coop/civ_guest.cpp`, and `mods/coop/civ.cpp` with binary-verified `Simulator::cCommManager::CreateCivCommEvent` (`0x00AEB1C0`):
- Hooked `CreateCivCommEvent` and monitored Host NPC relation transitions in `civ_rivals.cpp`, deduplicating (15 s) and relaying incoming NPC diplomacy alerts (`kSkNpcCommAlert = 24`) to the target Guest, which invokes `CreateCivCommEvent` locally and posts a readable feed notice.
- Added `civ.guest_planet_won_ui` to surface Guest planet-won end-of-stage UI cleanly when Host conquers the planet.
- Disable switches: `coop.fix civ.rivals_npc_comm_alerts off`, `coop.fix civ.guest_planet_won_ui off`.

## Verification
- Unit tests (`tests/civ_rivals_tests.cpp` and `tests/civ_tests.cpp` under ASan/UBSan): verifies `NpcCommAlertMsg` codec, relation-threshold alert classification, and planet-won UI helper logic.
- Live `SPORE-lab` verification (lane 5, 0 faults on Host & Guest): `coop_rivals_civ.py` and `coop_civ_capture_credit.py` both `RESULT: OK`.
- no-fail-run: missing Guest Civ comm alert and planet-won UI found by binary audit of `0x00AEB1C0`; legacy behavior preserved behind `civ.rivals_npc_comm_alerts` and `civ.guest_planet_won_ui`.

## History
- 2026-12-22: opened and fixed (`civ.rivals_npc_comm_alerts`, `civ.guest_planet_won_ui`).
