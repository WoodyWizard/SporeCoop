---
id: BUG-1982
title: Tribe: weapon readiness reads a creature death flag beyond the target combatant
status: fixed
kind: crash
stage: Tribe
reported: 2026-12-19
source: Tribe combat HUD audit of BUG-1683 against native 0xD1FF8D and 0x8E8230
role: host
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: b6beca4c
tests: tests/tribe_tests.cpp, guest_befriend_tribe, rivals_tribe_polish
switch: tribe.combatant_alive
signature:
docs:
related: BUG-1683, BUG-1969, BUG-1974
---

## Report
`member_in_combat()` in `mods/coop/tribe.cpp` treated a citizen's combat target (`c + 0xE7C`) as a `cCreatureBase*` and passed it to `game::is_dead(tgt)`, causing wrong weapon-readiness decisions and an out-of-bounds heap read (~3 KB past hut/tool-rack `cCombatant` subobjects) with crash risk on active Tribe host paths (`host_social_play`, `host_send_combat_and_cd`, `autosave_crisis_reason`).

## Root cause
Disassembly of GOG 2024 `SporeApp.exe` confirms `cCreatureBase::GetCombatTarget` (`0x00C0EFC0`: `mov eax, [ecx+0xE7C]; ret`) returns a `cCombatant*` (subobject at creature `+0x5A8` or hut/rack `+0x120`), not a `cCreatureBase*`. Native `AbilityBar_Status` (`0x00D1FCC4..0x00D1FCD9`) and `AbilityBar_Use` (`0x00D1FF8D..0x00D1FFA6`) call `cCombatant::GetState` (`0x008E8230`: `mov eax, [ecx+0x34]; ret`) and treat state `2` as dead. Calling `game::is_dead(tgt)` read `*(uint8_t*)(tgt + 0xB5E)` without any `skg::readable` guard.

## Fix
- `mods/coop/tribe_logic.h`: added `kCombatantStateOff = 0x34`, `kCombatantDeadState = 2`, and `combatant_state_alive(int state)`.
- `mods/coop/tribe.cpp`: guarded `member_in_combat()` with `COOP_FIX("tribe.combatant_alive", "BUG-1982")` to verify `skg::readable((const uint8_t*)tgt + 0x34, 4)` and `combatant_state_alive(F<int>(tgt, 0x34))`.
- `tests/tribe_tests.cpp`: added `bug1982_combatant_alive()` testing a compact `0x38`-byte `cCombatant` buffer under ASan/UBSan.

## Verification
- FAIL pre-fix in `out/dec19d/tribe/combat-before.log` (ASan `heap-buffer-overflow` 2854 bytes past a 56-byte `cCombatant` region, plus inverted live/dead readiness).
- PASS `tests/tribe_tests.cpp` (`bug1982_combatant_alive` under ASan/UBSan), `make test`, `binary_truth_check.py`, and live `SPORE-lab` `guest_befriend_tribe` and `rivals_tribe_polish` (`out/lab/20261219-182653`, 0 faults).

## History
- 2026-12-19: opened from native disassembly and ASan repro, fixed in `b6beca4c`, and verified with ASan unit tests and live `SPORE-lab` Tribe runs.
- 2026-12-19: released in 0.8.9.
