---
id: BUG-2029
title: Tribe: allow Guest consequence abilities with armed tribesmen, fix delayed Tribal ability bar latch, restore Guest ground move arrows/voice and avoid Outfitter full-world reload snap
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-22
source: YouTube stream KxAADnVfWVk audit (2026-12-21)
role: both
versions: 0.8.8.7, 0.8.9
fixed_in: 0.8.10
branch: main
commits: 6c6ea6b2, 76a25883
tests: tests/tribe_tests.cpp, rivals_tribe_abilities_pets, tribe_tools_all
switch: none (consequence caster fallback, cache readiness and Outfitter sync)
signature:
docs:
related:
---

## Report
In Tribal Stage co-op on Guests:
1. Consequence abilities (Traps, Refreshing Storm, Flying Fish, Fire Bombs, Fireworks, Beastmaster) were greyed out or denied once all of a Guest's tribesmen equipped weapons or instruments (tools `1..6`).
2. The Tribal consequence ability bar frequently appeared late or stayed missing after world load / Tribal intro until a tool hut was bought or the stage reloaded.
3. Right-click ground move orders on Guests produced no ground move arrow VFX and no move confirmation voice line; exiting `local_play()` (e.g. after Outfitter) also snapped mirrors harshly when > 8 m off.

## Root cause
Observed via `SporeApp.exe` disassembly and code inspection:
1. `cCreatureCitizen::GetAbilityCount` (`0x00C24DB0`) adds `tool_slots = 2` for tools `1..6`, `1` for `{9, 0xB}`, and `0` for `{0, 7, 8, 10}`, while `GetAbility` (`0x00C24E40`) only maps `species_count + 1..6` when `IsLeader` is true, returning NULL at `species_count + 7` for `tool_slots == 2`. Earlier fixes rejected armed citizens (`1..6`) outright instead of swapping `kHeldToolOff` to `0xB` (1 tool slot) with `ScopedTribeInt` during ability probe, use, and active BT ticks.
2. `history.cpp` (`invalidate_consequence_ability_cache`) latched `g_conseq_cache_mode = modes::kTribe` as soon as `AbilityBar_ptr` existed, even during the Tribal intro cinematic or before `tribe::player_tribe()` had a live leader (`+0x11C`), leaving an empty bar latched for the whole epoch. `g_guest_next` was also not reset on world load, and `bar_rebuild_task` (`mods/coop/tribe_abilities.cpp`) did not clear cached bitmasks `0x05FF7BAF` / `0x05FF7BB6` before calling `AbilityBar_Rebuild`.
3. `h_WalkSelected` (`mods/coop/tribe.cpp`) intercepted Guest clicks and returned `0` without spawning the vanilla move arrow effect (`cGameViewManager::Get()->vt[0x6C](0x01D110A0, pos)`, verified at `0x00CD05C1..0x00CD05D4`) or playing citizen voice (`vt[0xF0](4)`, verified at `0x00CD0673..0x00CD0680` and `0x00C22E10`).

## Fix
- `mods/coop/tribe_logic.h`, `mods/coop/tribe_abilities.cpp`, `mods/coop/tribe.cpp`:
  - Update `needs_staff_slot_for_consequence` to `held != 9 && held != 0xB` (covering armed tools `1..6`), update `can_temp_lead_for_consequence(..., allow_armed)`, and add `pick_conseq_caster`.
  - In `host_consequence_ability` (`tribe_abilities.cpp`), prefer unarmed / co-chief Guest members first and fall back to live armed adults (`1..6`) using `ScopedTribeInt(kHeldToolOff, 0xB)` (including Rivals chieftain and `chieftain_ability_recharge_sec`), align Guest `h_BarStatus`, and remove the `!(held in 1..6)` filter in `h_BTTick` (`tribe.cpp`) so active consequence BT ticks keep the temporary `0xB` staff slot.
- `mods/coop/history.cpp` & `mods/coop/tribe_abilities.cpp`:
  - Gate `invalidate_consequence_ability_cache` for `modes::kTribe` on `!world::cinematic_playing()`, non-null `tribe::player_tribe()`, and a live `mpLeader` (`+0x11C`) before latching `g_conseq_cache_mode`.
  - Reset `g_guest_next = 0` on world/session reset, and erase `0x05FF7BAF` / `0x05FF7BB6` via `SporeCoop::Player_RemoveProperty` inside `bar_rebuild_task`.
- `mods/coop/tribe.cpp` & `mods/coop/tribe_mirrors.cpp`:
  - In `h_WalkSelected`, spawn `0x01D110A0` via `Simulator::cGameViewManager::Get()->vt[0x6C]` and play voice `vt[0xF0](4)` on the first selected live mirror when `!ids.empty()`.
  - In `away_tree_end_tick`, set a 2.5 s post-`local_play()` window softening `kMirrorWalkMax` / `drive::step` snap threshold from 8 m to 20 m.
- `tests/tribe_tests.cpp`:
  - Add unit tests for armed consequence caster fallback and priority ordering (`pick_conseq_caster`).

## Verification
no-fail-run: live YouTube stream KxAADnVfWVk (02:06:27, 02:12:04-02:13:25, 02:17:26) + SporeApp.exe disassembly (`0xC24DB0`, `0xCD05C1`)
- Host `make test HOSTCXX=clang++` (10/10 parts incl. `tribe_tests`): PASS
- Live SPORE-lab PASS: `20261222-125529` (`rivals_tribe_abilities_pets`, `tribe_tools_all`, `rivals_tribe_pop_cap`)

## History
- 2026-12-22: opened.
- 2026-12-22: fixed in 6c6ea6b2, 76a25883; verified via `make test HOSTCXX=clang++` and live SPORE-lab (`20261222-125529`, `20261222-130347`, `20261222-130733`).
