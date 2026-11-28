---
id: BUG-1612
title: Civ Rivals guest vanilla diplomacy spends (mercenary hires, tribute, NPC gifts) are free and Civ Rivals city spawns bypass guest broadcast
status: fixed
kind: bug
stage: Civ
reported: 2026-11-28
source: 4-player Civilization Rivals AI playtest (v0.8.2.5, out/ai-playtest/20261128-010907, PLAYTEST-078, PLAYTEST-116) + Discord report (Хлебушек)
role: both
versions: 0.8.2.5
fixed_in: 0.8.2.6
branch: main
commits: 04e6e3f7
tests: rivals_civ, make test
signature: Guest hires ally/mercenary attack for 4,800 Sporebucks without wealth deduction; newly spawned Civ Rivals cities not broadcast via kNextCitySite
switch: rivals.civ_diplo_spend
docs:
related: BUG-1549 BUG-1581 BUG-0624
---

## Report
1. During the 4-player Civilization Rivals AI playtest (`PLAYTEST-078`, `PLAYTEST-116`), `guest3` accepted `$4,800` mercenary / allied-help diplomacy deals (`0x00CFF0F2`), and the NPC accepted (`"Alright, we'll get to work!"`), yet `guest3`'s wealth was never deducted.
2. Community Discord report (Хлебушек): cities sometimes failed to appear in Civilization stage.

## Root cause
1. `civ_rivals.cpp` overwrites a guest's local `mWealth` from host `SK_ASSIGN` every frame. While diplomatic gifts to rival players (`0x0526E4FB` -> `kSkDiploGift`), superweapons, vehicles, and planner builds were relayed to host, all other vanilla diplomacy `SpendMoney` calls on a guest (mercenary hire `0x00CFF0F2`, tribute demands, peace treaties, NPC diplomatic gifts) were never relayed to host, so the next `SK_ASSIGN` restored the pre-spend balance.
2. In `civ_rivals.cpp`, `host_ensure_assignments()` spawned missing NPC cities for unassigned guests via raw `civ::o_SpawnNextCity(ex, 1, nullptr)`, bypassing `civ::h_SpawnNextCity`'s `kNextCitySite | kFoundInstant` broadcast to guests. In `civ_guest.cpp`, `city_catch_up()` also returned early forever if `founded_here(ex) >= host_total` even when a timed founding callback failed to materialize the live cities.

## Fix
- Added `COOP_FIX("rivals.civ_diplo_spend", "BUG-1612", ...)` and `kSkDiploSpend (19)` wire codec (`DiploSpendMsg`) in `mods/coop/civ_rivals_logic.h` and `mods/coop/civ_rivals.cpp`: unmatched guest `SpendMoney` calls outside the planner and suppressed build/vehicle paths are flushed to host on the next tick (`guest_flush_diplo_spend`), charged via `host_charge_player`, and immediately broadcast via `SK_ASSIGN`, while holding guest wealth sync briefly in flight.
- Added `civ::host_spawn_next_city_instant()` (`mods/coop/civ.cpp`) so Civ Rivals guest-nation city spawns go through `h_SpawnNextCity` and broadcast `kNextCitySite | kFoundInstant` to all guests immediately.
- Added 15-second stall recovery (`city_catchup_stalled`) in `mods/coop/civ_guest.cpp` if `founded >= host_total` while live city count remains behind.
- Added unit tests in `tests/civ_rivals_tests.cpp` and `inc=`/`diplo_spends=` diagnostics in `coop.civ rivals`.

## Verification
- PASS run: `out/lab/20261128-125336` (`rivals_civ` PASS, 0 faults; host `civ_rivals` telemetry confirmed `diplo_spends=0`, `assigned=2`).
- Unit tests: `tests/civ_rivals_tests.cpp` (`test_diplo_spend_and_city_catchup_stall`) and full `make test` PASS.
- no-fail-run: reproduced in 4-player AI playtest `out/ai-playtest/20261128-010907` (`PLAYTEST-078`, `PLAYTEST-116`).
