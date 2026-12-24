---
id: BUG-2077
title: tribe: guest crash in map_int_whatever_find when a tribe baby grows up (wrong stdcall CC on TribeBaby_GrowthProgress and TribeRoster_ActivityStatus)
status: fixed
kind: crash
stage: Tribe
reported: 2026-12-23
source: Discord #bug-reports (leandrocrl, crash-20261223-214450.txt/.dmp)
role: guest
versions: 0.8.10.2
fixed_in: 0.8.11
branch: main
commits: de62a646 c5d0d5db
tests: make test, tribe_coop
signature: 0xC0000005 map_int_whatever_find+0x14 TribeBaby_GrowthProgress 0x00CC5280
docs: data/symbols/overrides_dc04aee5.sym
related: BUG-0857, BUG-1987
---

## Report
Player `leandrocrl` reported a Guest crash in Tribal stage on v0.8.10.2 (`crash-20261223-214450.txt` / `.dmp`): `0xC0000005` read at `0x03ED8573` inside `map_int_whatever_find+0x14` immediately when a baby grew up into an adult villager.

## Root cause
In `mods/coop/tribe_selection.cpp`, `SporeCoop::TribeBaby_GrowthProgress` (`0x00CC5280`) and `SporeCoop::TribeRoster_ActivityStatus` (`0x00CCA550`) were declared as `SK_STDCALL` instead of `SK_THISCALL`. Disassembly of retail `SporebinEP1/SporeApp.exe` (`dc04aee5`) and `spore-decomp` confirmed both functions expect `cNpcCtrl*` in `ECX` (`thiscall`, `ret 4` / `ret 8`). Calling them without setting `ECX` passed stale register garbage as `this`, causing `map_int_whatever_find+0x14` to dereference an invalid tree root pointer when a baby transitioned to adult on Guest.

## Fix
1. Changed `TribeBaby_GrowthProgress` (`0x00CC5280`) and `TribeRoster_ActivityStatus` (`0x00CCA550`) hook/call signatures in `mods/coop/tribe_selection.cpp` from `SK_STDCALL` to `SK_THISCALL` and passed `a_NpcCtrl()` as `this` on Host calls (`de62a646`).
2. Updated `data/symbols/overrides_dc04aee5.sym` comments for both symbols from `stdcall` to `thiscall` (`c5d0d5db`).

## Verification
PASS: `make test` (all 10 suites including ASan/UBSan/TSan and Windows cross-build) and live 2-instance lab run `out/lab/20261223-204323` (`tribe_coop` PASS, 0 host/guest faults, live baby-to-adult growth mirrored cleanly on Guest).
no-fail-run: crash reproduced directly from user minidump `crash-20261223-214450.dmp` and EP1 disassembly of `0x00CC5280` / `0x00CCA550`.

## History
- 2026-12-23: triaged from Discord #bug-reports crash dump (`leandrocrl`, v0.8.10.2), fixed in `de62a646` and documented in `c5d0d5db`.
- 2026-12-23: released in 0.8.11.
