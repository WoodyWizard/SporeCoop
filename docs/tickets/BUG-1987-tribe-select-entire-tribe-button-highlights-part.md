---
id: BUG-1987
title: Tribe: Select Entire Tribe button highlights partner roster cards and spams ownership error toast
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-20
source: Discord #general (2026-12-20)
role: host, guest
versions: 0.8.9
fixed_in: 0.8.9.1
branch: main
commits: aa0b934b
tests: tests/tribe_tests.cpp, tribe_foreign_click, make test
signature:
docs:
related: BUG-1810
---

## Report
In Tribe Together mode, clicking the "Select Entire Tribe" button in the right-side tribe roster panel visually highlights the partner's tribe member cards and spams the "you can't select them because they are not yours" notification toast.

## Root cause
Disassembly of GOG 2024 `SporeApp.exe` shows two issues in `cTribeRosterUI`:
1. `TribeRoster_HandleMessage` (`0x00CCB5A0`) on message `0x061ED580` ("Select Entire Tribe") iterates every member of the shared tribe, including members owned by the co-op partner.
2. When a roster card is clicked or toggled (`0x00CC9360`), Spore sets the card's visual state `card+0x94 = 2` (glowing/highlighted) before posting `0x03DEB129`. When `h_SetSelected` refuses selection of a partner-owned citizen, `TribeRoster_SyncCitizenCard` (`0x00CCB270`) compares the cached entry state (`0`) against `citizen->IsSelected()` (`0`) at `0x00CCB2FB` and short-circuits without calling `TribeRoster_PostCardState(roster, citizen, 0)` (`0x00CCB170`), leaving the partner's roster card visually highlighted while `foreign_note_tick` fires the ownership warning toast.

## Fix
- `data/symbols/overrides_dc04aee5.sym`: added verified symbols `SporeCoop::TribeRoster_PostCardState=0x00CCB170`, `SporeCoop::TribeRoster_SyncCitizenCard=0x00CCB270`, and `SporeCoop::TribeRoster_HandleMessage=0x00CCB5A0`.
- `mods/coop/tribe_logic.h`, `mods/coop/tribe.cpp`: added `g_own_sel_n` tracking and `should_notify_foreign_selection()` so mixed/bulk selections suppress the foreign-ownership toast while pure clicks on a partner's member still show it.
- `mods/coop/tribe.cpp`: hooked `TribeRoster_SyncCitizenCard` (`0x00CCB270`) to explicitly call `TribeRoster_PostCardState(roster, citizen, 0)` (`0x00CCB170`) when a foreign citizen's selection was refused, clearing the stuck highlight; hooked `TribeRoster_HandleMessage` (`0x00CCB5A0`) on `0x061ED580` ("Select Entire Tribe") in Together mode to toggle only local living adult members and refresh `cGameTerrainCursor::Get()`.
- `tests/tribe_tests.cpp`: extended `bug1986_and_1987_tribe_audio_and_selection()` to verify `should_notify_foreign_selection()`.

## Verification
- no-fail-run: `cTribeRosterUI` `0x061ED580` and `0 == 0` short-circuit at `0x00CCB2FB` verified directly in GOG 2024 `SporeApp.exe` disassembly and locked with `binary_truth_check.py`, unit tests, and live `SPORE-lab` foreign-click test.
- PASS `make test` (`tests/tribe_tests.cpp` `bug1986_and_1987_tribe_audio_and_selection` + all suites) and `tools/tests/binary_truth_check.py`.
- PASS live `SPORE-lab` `tribe_foreign_click` (45 s) in `out/lab/20261220-181848` (0 host/guest faults).

## History
- 2026-12-20: opened from Discord #general report and GOG 2024 disassembly.
- 2026-12-20: fixed in `aa0b934b` and verified with unit tests and live `SPORE-lab` runs (`out/lab/20261220-181848`).
- 2026-12-20: released in 0.8.9.1.
