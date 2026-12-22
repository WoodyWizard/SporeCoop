---
id: BUG-2032
title: Civ Rivals: clean up dead Guest vehicle ghosts from roster and cap, clear pre-existing NPC air designs and save-window Host civ leaks, use cTurret::TakeDamage for ruined turrets and cull distant superweapon whiteouts
status: fixed
kind: bug
stage: Civ
reported: 2026-12-22
source: YouTube stream KxAADnVfWVk audit (2026-12-21)
role: client
versions: 0.8.8.7, 0.8.9
fixed_in: 0.8.10
branch: main
commits: d92c94aa
tests: tests/civ_tests.cpp, civ_mirror_remove, rivals_civ, rivals_civ_spec_sw
switch: none (dead wreck cleanup, air unlock gate and turret damage fix)
signature:
docs:
related:
---

## Report
On Guests in Civilization Rivals: destroyed vehicles remained stuck as ghost entries occupying the player's roster and vehicle cap; 1-city Guest nations prematurely unlocked Airplanes (and saw 4-city Supremacy unlocks during save/pre-assign windows when Host had 4+ cities); destroyed city turrets lost their ruined smoke/explosion visuals; and superweapon FX fired at distant cities triggered blinding full-screen whiteout flashes on the Guest camera.

## Root cause
1. `h_VTakeDamage` in `civ_shots.cpp` still allowed non-SW Guest local vehicle damage (`att == nullptr` AoE/splash) to kill Guest mirrors locally; `civ_guest.cpp` unbound `kVDead != 0` vehicles without calling `kill_local(v)` (`Vehicle_Remove`); `civlogic::kill_unseen` and `pump_kills` skipped `dead == true` vehicles; and `all_vehicles()` filters out `kVDead != 0` so unbound wrecks stayed linked in `civ+0xB0/+0xD4`.
2. Pre-existing non-zero NPC Air vehicle design keys (`0x8F963DCB`, `0x1F2A25B6`, `0x2A5147A9`) were never cleared before 4 cities, `h_UIMessage` had no local `loco == 2` air unlock gate, and `GameCiv_IsAirUnlocked` (`0x00CF7760`, `__thiscall bool(void*)`, checks `GetPlayerCivilization()+0x298 >= 3`) fell through to Host's `orig_player_civ()` during `g_in_save` or before `SK_ASSIGN`.
3. `guest_turrets()` in `civ.cpp` called base `a_CombatantDamage` instead of `Simulator::cTurret::TakeDamage` (`0x00BD0660`, `o_TTakeDamage`), bypassing turret ruin/smoke/explosion VFX.
4. `guest_sw_fx()` ran directly inside `Present()` and replayed screen-flashing superweapon tools (`sw_type` 1/2/5/8) for every foreign city regardless of Guest camera position.

## Fix
1. Dropped all non-`g_applying` Guest vehicle damage in `h_VTakeDamage` while `!local_play()`; called `kill_local(v)` before `gv_unbind(id)` for bound `kVDead != 0` mirrors in `civ_guest.cpp`; updated `civlogic::kill_unseen` and `pump_kills` to remove dead-but-still-listed objects; and added `sweep_guest_dead_wrecks()` over raw `cGameNounManager::GetAllVehicles` to unlink any stray Guest wrecks from `civ+0xB0/+0xD4`.
2. Added `enforce_civ_air_designs()` in `civ_rivals.cpp` to save and zero pre-existing NPC Air design keys via `Civ_SetDesign` while `!civ_air_unlocked(civ)` (restoring them at 4+ cities and across saves), gated `loco == 2` locally in `civ.cpp::h_UIMessage` with `i18n::tr("Air vehicles unlock at 4 cities")`, and hooked `GameCiv_IsAirUnlocked` (`0x00CF7760`) so Civ Rivals Guests always check their own `my_civ` city count (`>= 4`).
3. Updated `civ.cpp::guest_turrets()` to call `o_TTakeDamage((uint8_t*)t + 0x588, cur_hp + 10.f, 0xFFFFFFFFu, 0, zero, nullptr)` when transitioning turrets to ruined state.
4. Deferred `civ_shots.cpp::guest_sw_fx()` out of `Present()` via `H->run_outside_frame` with `LiveRef` + stage epoch checks, and culled screen-flashing SW 1/2/5/8 replays for non-own cities far from or behind Guest's `cViewer` camera (`App::IGameModeManager::Get -> vt+0x58 -> +0x30..+0x38`).

## Verification
no-fail-run: live YouTube stream KxAADnVfWVk (02:37:35-02:44:50) + SporeApp.exe disassembly (`0xCF7760`, `0xBD0660`, `0xBF2240`)
- Host `make test HOSTCXX=clang++` (10/10 parts incl. `civ_tests` & `re_lint` for `GameCiv_IsAirUnlocked`): PASS
- Live SPORE-lab PASS: `20261222-125529` (`civ_mirror_remove`, `rivals_civ_spec_sw`), `20261222-130347` (`rivals_civ`)

## History
- 2026-12-22: opened.
- 2026-12-22: fixed in d92c94aa; verified via `make test HOSTCXX=clang++` and live SPORE-lab (`20261222-125529`, `20261222-130347`, `20261222-130733`).
