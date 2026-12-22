---
id: BUG-2050
title: "Adventure: missing downed captain countdown/revive HUD, shared Lives counter, and Adventure Editor act/captain UI refresh"
status: fixed
kind: bug
stage: Adventure
reported: 2026-12-22
source: UI audit + binary census
role: Both
versions: 0.8.9.1
fixed_in: 0.8.9.1
branch: main
commits: a454c512 f13fbbbf
tests: coop_adventure_shared.py, coop_adv_editor.py, adventure_tests.cpp
signature:
docs:
related: BUG-0863, BUG-1671, BUG-2015, BUG-2016
---

## Report
Two Galactic Adventures UI visibility gaps affected players in Play mode and Shared Adventure Editor:
1. In GA Play mode, when a captain went down (`GuestRespawnState`), neither the downed captain nor teammates saw a center countdown / teammate revive progress bar, overhead/edge `"DOWN"` markers, or a live shared `"Lives: X/Y"` counter in the status HUD.
2. In Shared Adventure Editor (`adv_editor.cpp`), when a remote peer added an Act (`AddAct`), deleted an Act (`DeleteAct`), or changed the adventure captain (`SetCaptainAsset`), the local top Act tab strip and captain selector UI did not refresh immediately until the user clicked another UI panel.

## Root cause
1. `adventure.cpp` tracked downed state, revive timing, and shared party lives internally without exposing HUD query helpers to `coop.cpp`.
2. `adv_editor.cpp` executed `o_AddAct`, `o_DeleteAct`, and `o_SetCaptainAsset` natively without posting UTFWin refresh message `0x072BDB11` and calling `ScenarioEdit_RefreshUI` (`0x00EFC740`).

## Fix
Added `adventure.downed_hud` and `adv_editor.ui_refresh` (`BUG-2050`, default `true`) in `mods/coop/adventure.h`, `mods/coop/adventure.cpp`, `mods/coop/coop.cpp`, and `mods/coop/adv_editor.cpp`:
- Exported `adventure::local_downed_hud`, `adventure::partner_downed_tag`, `adventure::party_lives_hud`, and `adventure::play_state_now`; wired localized EN/RU center downed countdown + revive progress bar, overhead/off-screen `"DOWN"` partner indicators, and `"Lives: X/Y"` status box lines in `coop.cpp`.
- Posted `0x072BDB11` via `App_MessageManager_Get` (`vt+0x14`) and called `ScenarioEdit_RefreshUI` after `o_AddAct`, `o_DeleteAct`, and `o_SetCaptainAsset` in `adv_editor.cpp` (`apply_op_native_now` and `reconcile_snapshot_native_now`).
- Disable switches: `coop.fix adventure.downed_hud off`, `coop.fix adv_editor.ui_refresh off`.

## Verification
- Unit tests (`tests/adventure_tests.cpp` under ASan/UBSan): verifies GA downed captain HUD countdown/revive progress math, teammate revive without life spend, and shared `"Lives: X/Y"` formatting.
- Live `SPORE-lab` verification (lane 7, 0 faults on Host & Guest): `coop_adventure_shared.py`, `coop_adv_editor.py`, and `coop_adventure_enemies.py` all `RESULT: OK`.
- no-fail-run: missing GA Play downed/lives HUD and Adv Editor panel refresh found by UI audit; legacy behavior preserved behind `adventure.downed_hud` and `adv_editor.ui_refresh`.

## History
- 2026-12-22: opened and fixed (`adventure.downed_hud`, `adv_editor.ui_refresh`).
