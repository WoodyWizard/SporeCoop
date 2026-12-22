---
id: BUG-2037
title: "Creature: Own Wallet +N DNA floating popup shows paced bar step and partner part-unlock notices omit part names"
status: fixed
kind: bug
stage: Creature
reported: 2026-12-22
source: UI audit + binary census
role: Both
versions: 0.8.9.1
fixed_in: 0.8.9.1
branch: main
commits: a454c512 349ed351
tests: coop_dna_own.py, coop_parts_shared.py, dna_tests.cpp
signature:
docs:
related: BUG-0401, BUG-0510, BUG-1291
---

## Report
Two Creature Stage progression feedback issues existed in co-op:
1. In Own-Wallet mode with DNA pacing active, earning DNA (e.g. `+25` full wallet gain paced to `+12` brain bar raise) only showed the paced bar step (`+12`) in the floating gold DNA popup above the avatar instead of the full spendable `+25` received.
2. When a partner unlocked a new Creature part, the notification toast only said `"Alice found 1 part"` without naming the unlocked part.

## Root cause
1. `game::dna_set_and_bar` passed the paced `raise` to `AddEvolutionPoints`, which internally forwarded `raise` to `cCreatureUI_AddDnaGain` (`0x00D2E2E0`), and then updated spendable DNA silently via `SetEvolutionPoints`.
2. `parts.cpp` formatted only `keys.size()` instead of resolving the part's localized display name (`0x8F6FC401`) from `IPropManager::GetPropertyList` + `App::Property::GetText` + `LocalizedString::GetText`.

## Fix
Added `creature.dna_popup_full` and `parts.unlock_notify` (`BUG-2037`, default `true`) in `mods/coop/game.h`, `mods/coop/game.cpp`, `mods/coop/dna.cpp`, and `mods/coop/parts.cpp`, plus binary-verified GOG 2024 `SporebinEP1` symbols `SporeCoop::cCreatureUI_AddDnaGain` (`0x00D2E2E0`), `App::Property::GetText` (`0x006A1360`), `_ZN15LocalizedStringC2Ev` (`0x006B4FF0`), `_ZN15LocalizedStringD2Ev` (`0x006B51D0`), and `LocalizedString::GetText` (`0x006B5550`):
- Hooked `cCreatureUI_AddDnaGain` under `CALL_GUARD("game.dna_popup_override", g_in_dna_popup_override)` so `dna_set_and_bar` replaces the paced `raise` popup with ONE clean floating gold `+full` popup (with direct `show_creature_dna_popup` fallback when `step <= 0`).
- Added `resolve_part_name(Key)` unpacking `k.first` = instance (`lo`), `k.second` = group (`hi`, default `0x40626000`) per `PackPartKey` (`0x00593980`) and looking up `0x8F6FC401` via `IPropManager` vtable `+0x2C`, `Property::GetText`, and `LocalizedString::GetText`, with coalesced 0.75 s per-origin rate-limiting and count fallback for bulk bursts (`> 8` parts) while keeping `kKindSet` join sync silent.
- Disable switches: `coop.fix creature.dna_popup_full off`, `coop.fix parts.unlock_notify off`.

## Verification
- Unit tests (`tests/dna_tests.cpp` under ASan/UBSan): verifies `creature_dna_popup_override` and `creature_dna_popup_direct` across 2p/3p/4p paced gains, debt repayment, reload wallet drops, setbacks, and NaN/Inf guards.
- Live `SPORE-lab` verification (lane 3, 0 faults on Host & Guest):
  - `coop_parts_shared.py`: `RESULT: OK`; live logs confirmed real localized part names resolved on both peers (`"Alice unlocked part: MumblyJoe: it is in your editor too"`, `"Bob unlocked part: Proprioceptive Flex: it is in your editor too"`).
  - `coop_dna_own.py`: `RESULT: OK`.
- no-fail-run: visual/notification enhancements discovered by UI audit; legacy behavior preserved behind `creature.dna_popup_full` and `parts.unlock_notify`.

## History
- 2026-12-22: opened and fixed (`creature.dna_popup_full`, `parts.unlock_notify`).
