---
id: BUG-1985
title: Creature & Tribe: combat music gets stuck after fights from puppet kAvatarBit counter corruption and teardown leaks
status: fixed
kind: bug
stage: Creature, Tribe
reported: 2026-12-20
source: Discord #general (2026-12-20)
role: host, guest
versions: 0.8.9
fixed_in: 0.8.9.1
branch: main
commits: aa0b934b
tests: tribe_theme_end, guest_befriend_creature, puppet_after_social, make test
signature:
docs:
related: BUG-1842
---

## Report
Combat music sometimes gets stuck looping indefinitely after fights end, especially in Creature Stage (and occasionally in Tribe Stage after combat interruptions).

## Root cause
Disassembly of GOG 2024 `SporeApp.exe` identified four interacting leaks:
1. `cCreatureGame::UpdateAudio` (`0x00D4230A`) drives the `infight` (`0x8208C446`) audio property from unsigned `[cCreatureModeStrategy + 0x24]` (`0x0169E294`), which is never reset across mode transitions, editor trips, or world reloads.
2. `h_NPCTickAI` (`mods/coop/game.cpp`) temporarily sets `kAvatarBit` (`0x200`) on a guest puppet (`BUG-1842`). When multiple NPCs fight a guest puppet, `BT_Attack_AcquireCombatSlot` (`0x00D67870`) reads `target->mFlags & 0x200` and flips the shared `CombatGroup->mbTargetingAvatar` (`+0x1A8`), causing unmatched `ExecuteAction(0xD3353637, {0,0,1})` increments or decrements (`0 -> 0xFFFFFFFF`, leaving `infight = 4294967295.0f` permanently).
3. Suppressing or interrupting NPC combat via `ai_skip_sentinel()` or social transitions left `BT_Attack` (`0x02D852E6`) active without running its exit handler, and `crg_meteors` (`0x413DF353`) could remain set after meteor events ended.
4. In Tribe Stage, `h_CitizenTeardown` (`mods/coop/tribe.cpp`) zeroed/wiped the citizen BT stack (`memset(ai+0x1D0, 0xFF, 0x418)`) without terminating `BT_Fight` (`0x05218BB3`), leaking `TribeTheme_Stop` for the combat music slot.

## Fix
- `data/symbols/overrides_dc04aee5.sym`: added verified symbol `SporeCoop::BT_Attack_AcquireCombatSlot=0x00D67870`.
- `mods/coop/audio.h`, `mods/coop/audio.cpp`: exposed `audio::set_property(prop_hash, val)` (guarded by `CALL_GUARD("audio.set_prop", g_in_set_prop)`) and `infight`/`heals`/`underflows` counters in `coop.audio`.
- `mods/coop/drama.h`, `mods/coop/drama.cpp`: added `drama::meteor_active()` reading `g_last_event[3] + 0xC`.
- `mods/coop/game.h`, `mods/coop/game.cpp`: hooked `BT_Attack_AcquireCombatSlot` (`0x00D67870`) to temporarily strip borrowed `kAvatarBit` from `g_swap_puppet` (using `swap_open`/`swap_close`); hooked `App::cCreatureModeStrategy::ExecuteAction` (`0x00D39360`) to guard `0xD3353637` (`msg[2] == 0`) against unsigned underflow; added `game::has_bt_node(c, node_id)` and `game::exit_bt(c)`; added `combat_music_tick()` to reset `[cCreatureModeStrategy + 0x24]`, `infight`, and `crg_meteors` on world/mode transitions and reconcile leaked counts every 0.5 s against live `BT_Attack` nodes targeting the local avatar.
- `mods/coop/social.cpp`, `mods/coop/npc.cpp`: called `game::exit_bt(c)` when `has_bt_node(c, 0x02D852E6u)` during combat aggro clear, social engagement, and `ai_skip_sentinel()` bypasses.
- `mods/coop/tribe.cpp`: scanned the 6 BT frames in `h_CitizenTeardown` for `BT_Fight` (`0x05218BB3`) and called `stop_theme_slot(slot)` before wiping the BT array.

## Verification
- no-fail-run: counter corruption, uint32 underflow, and Tribe BT_Fight teardown leak verified directly via GOG 2024 `SporeApp.exe` disassembly (`0x00D4230A`, `0x00D67870`, `0x00D39360`) and `binary_truth_check.py`.
- PASS `make test` and `tools/tests/binary_truth_check.py`.
- PASS live `SPORE-lab` `tribe_theme_end` (41 s), `guest_befriend_creature` (250 s), and `puppet_after_social` (101 s) in `out/lab/20261220-181848` (0 host/guest faults).

## History
- 2026-12-20: opened from Discord #general report and GOG 2024 disassembly.
- 2026-12-20: fixed in `aa0b934b` and verified with `make test` and live `SPORE-lab` runs (`out/lab/20261220-181848`).
- 2026-12-20: released in 0.8.9.1.
