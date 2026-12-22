---
id: BUG-2044
title: "Civilization: right-rail vehicle roster owner filtering and live vehicle order status badges missing"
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
tests: coop_rivals_civ.py, coop_civ_capture_credit.py, civ_tests.cpp
signature:
docs:
related: BUG-1549, BUG-1987
---

## Report
In Civilization Stage's right-side vehicle roster (`cCivUI`):
1. In Civ Rivals, when a Guest took over an NPC nation (`apply_guest_perspective`), their existing/new vehicles could be missing from the right-rail roster or mixed with vehicles belonging to other players.
2. On Guests, mirrored vehicles had no local native order AI, so `cCivUI_UpdateVehicleOrderIcon` (`0x00CE95E0`) showed idle/blank order status badges instead of attack/trade/convert/move icons.

## Root cause
1. `cCivUI_AddVehicleToRoster` (`0x00CEB5B0`) was not rebuilt for the Guest's taken-over nation after `apply_guest_perspective` and did not filter foreign-owned vehicles cleanly.
2. Vehicle order icon updates read `cVehicle::GetCurrentOrder` locally, which was always idle on Guest mirrors because orders execute on the Host.

## Fix
Added `civ.roster_owner_filter` and `civ.roster_order_badges` (`BUG-2044`, default `true`) in `mods/coop/civ_logic.h`, `mods/coop/civ_internal.h`, `mods/coop/civ.cpp`, `mods/coop/civ_host.cpp`, `mods/coop/civ_guest.cpp`, and `mods/coop/civ_rivals.cpp` with binary-verified `SporeCoop::cCivUI_AddVehicleToRoster` (`0x00CEB5B0`) and `SporeCoop::cCivUI_UpdateVehicleOrderIcon` (`0x00CE95E0`):
- Filtered right-rail roster membership to locally owned vehicles and added `civ::rivals_rebuild_guest_roster(my_pol)` invoked immediately on Civ Rivals perspective swap.
- Replicated Host active vehicle order icon kinds to Guests and drove `cCivUI_UpdateVehicleOrderIcon` on Guest roster tiles so attack, trade, convert, and move order badges render live.
- Disable switches: `coop.fix civ.roster_owner_filter off`, `coop.fix civ.roster_order_badges off`.

## Verification
- Unit tests (`tests/civ_tests.cpp` under ASan/UBSan): verifies roster ownership filtering rules and vehicle order badge mapping/encoding.
- Live `SPORE-lab` verification (lane 5, 0 faults on Host & Guest): `coop_rivals_civ.py` and `coop_civ_capture_credit.py` both `RESULT: OK`.
- no-fail-run: missing Civ right-rail roster filtering and Guest order badges found by binary audit of `0x00CEB5B0`/`0x00CE95E0`; legacy behavior preserved behind `civ.roster_owner_filter` and `civ.roster_order_badges`.

## History
- 2026-12-22: opened and fixed (`civ.roster_owner_filter`, `civ.roster_order_badges`).
