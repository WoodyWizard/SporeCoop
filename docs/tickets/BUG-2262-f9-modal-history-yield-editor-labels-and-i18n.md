---
id: BUG-2262
title: F9 Z-order overlap with native modals and History, generic Editor label, delayed editor-exit toasts, and RU i18n polish
status: fixed
kind: bug
stage: UI
reported: 2026-12-31
source: YouTube playthrough audit (yZVymRQZivs)
role: host,guest
versions: 0.8.16 (7119e63c)
fixed_in: 0.8.17
branch: fix-0817-ui-vote
commits: b36c40d8
tests: make test, tests/ui_input_tests.cpp, tests/i18n_golden_tests.cpp
signature: "auto-opened F9 overlaps native modal or History; HUD shows [Editor]; RU KO/rescue/autosave wording unclear"
docs:
related: BUG-1885, BUG-2051, BUG-2240
switch: ui.modal_yield
---

## Report
During the YouTube co-op playthrough audit (`yZVymRQZivs`, items W1B1-16, W1B1-14, W1A-07, W1B1-13, W1B2-07/12, W2-05, W2-08, W3-50), multiple UI and localization polish issues were observed:
1. Auto-opened F9 dialogs could stack with interactive Spore native modals (`!kFlagIgnoreMouse`, e.g. save confirmation boxes) or remain stacked when Spore's fullscreen History timeline opened.
2. The Rivals tab header outside a stage read `"Rivals Stage Modes"` instead of `"Stage Modes"`.
3. Players in an editor always appeared as generic `[Editor]` in the HUD player list and F9 Lobby instead of stage-specific editor names (`Cell Editor`, `Creature Editor`, etc.).
4. Returning from an editor to gameplay waited for the periodic `menu_tick` cadence before clearing toast cover, delaying DNA return toasts behind the HUD; `g_dna_refund_owed` paid out silently; and DNA earned toasts did not distinguish Own Wallet from Shared Pool.
5. Russian translations had confusing or truncated phrasing for KO revive (`W2-05`), autosave indicator (`W3-50`), Pack Rescue vs KO Revive (`W2-08`), plus missing shared i18n keys for meal food/DNA toasts and `"no partner"`.

## Root cause
- `coop_ui::refresh()` showed `D.root` whenever `g_dialog.open` was true without checking whether an interactive native modal (`!kFlagIgnoreMouse`, excluding `D.root` and click-through `CRG_ClaimNest` captions) was visible over an auto-opened F9 (`vote_auto`), and `menu_check_task()` did not notify `coop_ui` when `g_history_up` transitioned `false -> true`.
- `coop.cpp` mapped `kEdit` / `kEditor` statically to `"Editor"` without remembering each player's last stage mode.
- `frame_local_update()` did not immediately uncover toasts or trigger `menu_check_task` on `kEdit`/`kEditor` exit, and `dna.cpp` credited `g_dna_refund_owed` without a notice.
- `mods/coop/i18n.cpp` reused `"спасение"` for both Pack Rescue and KO Revive cooldown and used `"в течение"` for the KO revive deadline.

## Fix
- Added `COOP_FIX("ui.modal_yield", "BUG-2262", g_modal_yield_fix, ...)` in `mods/coop/coop_ui.cpp` and pure logic helpers (`modal_window_is_interactive`, `should_yield_to_native_modal`, `HistoryYieldState`, `is_editor_stage_mode`, `hud_mode_label_key`) in `mods/coop/coop_ui.h`:
  - Auto-opened F9 (`vote_auto`) hides `D.root` and tooltips while an interactive native Spore confirm/message modal (`0x06318E78`, e.g. `"is saved."` / `"Do you want to save?"`) is visible, restoring cleanly when the modal closes while keeping stage-end/brain-upgrade celebration modals from hiding evolution votes and keeping manual F9 usable for modal chat tests.
  - When `g_history_up` transitions `false -> true` in `coop.cpp::menu_check_task()`, `coop_ui::on_history_visible(true)` closes F9 cleanly (still allowing explicit F9 reopen while History remains visible).
- Renamed `"Rivals Stage Modes"` -> `"Stage Modes"` in `mods/coop/coop_ui.cpp` (Rivals page only; unaffected in golden shots).
- Tracked per-player `last_stage_mode` (`g_last_stage_mode` and `g_remote_last_stage_mode` registered with `PLAYER_STATE` and `SESSION_STATE`) in `mods/coop/coop.cpp` and updated HUD and F9 Lobby player rows to display `Cell Editor`, `Creature Editor`, `Tribe Editor`, `Civ Editor`, `Space Editor`, or `Adventure Editor` (fallback `Editor`).
- Added `on_editor_exit_uncover()` in `mods/coop/coop.cpp` to clear toast cover and queue an immediate `menu_check_task` on gameplay return from an editor; added `"Queued DNA credited: +"` toast in `mods/coop/dna.cpp` on `g_dna_refund_owed` payout; appended Own Wallet vs Shared Pool context (`" (added to your DNA)"` / `" (shared pool)"`) in `mods/coop/session_glue.cpp` and `mods/coop/coop.cpp`.
- Updated RU translations and added all new 5-language keys in `mods/coop/i18n.cpp`, updated `tests/i18n_golden_tests.cpp` and `tests/golden_i18n_baseline.json`, and added `test_bug2262_modal_history_yield_and_editor_labels` in `tests/ui_input_tests.cpp`.
- switch: `ui.modal_yield` (`coop.fix ui.modal_yield off` disables auto-F9 modal yielding and History rising-edge close).

## Verification
- PASS unit check: `tests/ui_input_tests.cpp` (`test_bug2262_modal_history_yield_and_editor_labels`), `tests/i18n_golden_tests.cpp`, `tests/text_tests.cpp`, `tests/fixes_tests.cpp`, `tools/tests/i18n_audit_check.py --verify`, and `make test` / `make test-win` (ASan+UBSan, TSan, fuzz, lint, and Windows unit binaries all pass with 0 failures).
- no-fail-run: live Wine lab tests (including `coop_ui_golden.py` and modal chat tests) are deferred to post-merge integration by the lead agent; unit tests verify both `ui.modal_yield` enabled and disabled behavior, click-through vs interactive modal detection, History edge closing, stage-specific editor labels, and 5-language i18n integrity.

## History
- 2026-12-31: opened from YouTube playthrough audit (`yZVymRQZivs`, W1B1-16, W1B1-14, W1A-07, W1B1-13, W1B2-07/12, W2-05, W2-08, W3-50).
- 2026-12-31: fixed in `b36c40d8` on branch `fix-0817-ui-vote`.
- 2026-12-31: released in 0.8.17.
