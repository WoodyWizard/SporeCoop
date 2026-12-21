---
id: BUG-1688
title: "Civ Rivals: global Airplane unlock leak to 1-2 city Guests (ensure_civ_vehicle_designs) and 100% dead Guest superweapons (RefreshUnlocks missing + Host cPlayer cards)"
status: fixed
kind: bug
stage: Civ
reported: 2026-12-09
source: YouTube VOD (-xqGYWL9n-Q 02:42:26, 02:52:44, 03:46:20, 03:48:31, 03:53:59) + SporeApp.exe 0x00E2BF45 / 0x00BF2510 disassembly
role: guest
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: 3ec3e930, ef65d895
tests: rivals_civ, rivals_civ_spec_sw, tests/civ_rivals_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-1641, BUG-1663, BUG-1664, BUG-1679
---

## Report
Two critical Civilization Rivals unlock bugs verified by both YouTube VOD `-xqGYWL9n-Q` and `SporeApp.exe` disassembly:
1. **Airplanes unlock globally for ALL Guests with only 1-2 cities (`02:42:26`, `02:52:44`, `03:46:20`):**
   - `RolloverCivCity` (`0x00E2BF45..0x00E2BFA9`) enables the Air Vehicle buy button (`0x062D690F`) whenever `GetDesignKey(civ, DesignId(spec, loco=2)) != {0,0,0}` (NOT by checking `IsAirUnlocked` `civ+0x298 >= 3`).
   - `civ_rivals.cpp:552-647` (`ensure_civ_vehicle_designs`, runs every 0.25 s) loops `for (int loco = 0; loco <= 2; loco++)` with NO `civ+0x298 >= 3` (4-city) check, copying `loco == 2` from Host's `orig_player_civ()` (`597-616`) or any NPC (`620-630`) directly onto 1-2 city Guest nations!
   - `civ_host.cpp:1136-1169` (`host_buy`) also never checks `civ+0x298 >= 3` for `loco == 2` or coastal port for `loco == 1`.
2. **All Guest Civ abilities / superweapons 100% dead on non-converted nations (`03:48:31`, `03:53:59`), plus Host consequence cards leak onto Guests:**
   - `CanFireSuperweapon` (`0x00BF8B40`) checks `civ+0x484[type] != 0`, populated by `Civilization_RefreshUnlocks` (`0x00BF2510`).
   - `civ_rivals.cpp` only calls `a_CivRefreshUnlocks` inside `apply_city_specialty` (`341`) and `on_city_specialty_changed` (`1043`). If a Guest's assigned nation did not convert specialty, `pc+0x484[0..11]` stays all zeros on Host and `host_superweapon_request` (`civ.cpp:2602`) rejects every Guest superweapon!
   - Furthermore, `0x00BF2510` reads `cPlayer+0x10FC/+0x1100/+0x1104` (Host's consequence cards) instead of each player's own `history.cpp` cards.

## Root cause
- `civ_rivals.cpp:556` populates `loco == 2` without checking `civ+0x298 >= 3`; `civ_host.cpp:1145` lacks air/sea eligibility checks; `civ_rivals.cpp` omits `RefreshUnlocks` on nation assignment/capture and never maps per-player `history` cards into `civ+0x484..+0x48F`.

## Fix
- Gated Air vehicle design population (`loco == 2`) in `ensure_civ_vehicle_designs()`, `host_sync_guest_designs()`, and `guest_sync_own_species_and_designs()` (`mods/coop/civ_rivals.cpp`) plus `host_buy()` (`mods/coop/civ_host.cpp`) on `civ_air_unlocked_level(civ+0x298 >= 3)` (4+ cities) and coastal harbor check (`city_is_coastal()` / `harbor_pos_is_coastal()` in `mods/coop/civ_rivals_logic.h`).
- Hooked `Civilization_RefreshUnlocks` (`h_CivRefreshUnlocks`) in `mods/coop/civ_rivals.cpp` to temporarily swap `cPlayer+0x10FC/+0x1100/+0x1104` to each player's own `history::player_card()` consequence cards, and called `RefreshUnlocks` on nation assignment, city capture (`on_city_captured()`), and Guest perspective sync (`apply_guest_perspective()`).
- Verification scope: New C++ unit test `test_coastal_capital_and_air_unlock_guards()` in `tests/civ_rivals_tests.cpp` (`3ec3e930`) + `make test` + broad live SPORE-lab PASS (`out/lab/20261209-144554` `rivals_civ_spec_sw`; `145728` `rivals_civ`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-144554 (rivals_civ_spec_sw), out/lab/20261209-145728 (rivals_civ).

## History
- 2026-12-09: opened from YouTube VOD `-xqGYWL9n-Q` and `SporeApp.exe` disassembly.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
