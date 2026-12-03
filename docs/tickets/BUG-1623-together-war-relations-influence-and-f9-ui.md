---
id: BUG-1623
title: Together mode allows Declare war and shows Rivals-only Influence/NPC controls; F9 Settings pagination, chat wrap, tooltip, and close X fixes
status: fixed
kind: bug
stage: All
reported: 2026-12-02
source: Discord #russian (peaceduke) + AI blind UX playtest (out/ai-playtest/20261202-214950)
role: both
versions: 0.8.2.10
fixed_in: 0.8.3
branch: main
commits: 6fdee398, 04ff47cb
tests: rivals_tests, rivals_core, rivals_presets, make test
signature: Declare war clickable and accepted in All together mode; Influence Buy refuses with "only during an active stage" in Together; orphan Tribe header on Settings 2/4; F9 X close ignored under input lock
switch: rivals.together_guard
docs: docs/08-ui.md
related: BUG-0794 BUG-1579 BUG-1584 BUG-1597
---

## Report
1. Discord `#russian` (`peaceduke`) and blind UX playtest `out/ai-playtest/20261202-214950` (`creature` `Together`): inside F9 -> Rivals, players in an `All together` session could still click `Declare war` (creating War state despite `Partners as allies: On (locked)`), saw `Race >` / `Race progress` and `NPC Diplomacy & Influence` rows in a `Together` stage, and clicking `Buy +25 (50 DNA)` returned the misleading refusal `"Influence can only be bought during an active stage"` while playing a live Creature stage.
2. F9 UI layout/input issues from the same blind UX playtest: Settings page 2/4 ended with an empty orphaned `"Tribe"` group header and page 4/4 kept `>` enabled; clicking the `X` close button failed under Spore's input lock / modal boxes; long chat messages clipped mid-word due to fixed character-count wrapping; and the `cnext` hover tooltip rendered above the button directly over the chat log.

## Root cause
- `rivals::host_apply_relation()` never checked `any_rivals()` or `stage_is_rivals(current_stage())`, `rivals::set_stage_mode()` / `set_preset()` left stale `War` relations active when switching back to `Together`, and `rivals::ui_rows()` rendered Race progress, Player relations, Buy Influence, and NPC Diplomacy in `Together` stages.
- `rivals::host_apply_influence()` collapsed `!stage_is_rivals(st)` into the generic `"Influence can only be bought during an active stage"` message.
- `coop_ui.cpp`: `0xFFFFFFF2u` (`close`) was not registered in `g_btn_fn` for locked-input fallback (`BUG-0273`); `settings_entries()` sliced flat headers/items by `kSetRows` without avoiding orphan headers on the last row of a page and `refresh_settings()` did not disable `<` / `>` at bounds; `refresh_lobby()` wrapped chat by `kChatCols` (70 chars) instead of pixel glyph width; `refresh_tooltip()` placed single-line tooltips for the creation row above the button on top of the chat log.

## Fix
- Added `rivals::can_change_relations()` in `mods/coop/rivals_logic.h` and `COOP_FIX("rivals.together_guard", "BUG-1623", ...)` in `mods/coop/rivals.cpp`:
  - Blocked relation changes in `All together` and active `Together` stages (`"Player relations are only active in Rivals stages"`), cleared stale `War`/proposals when switching to `Together` or `All together`, distinguished `"Influence is only available in Rivals stages"` from inactive stages, and hid Race/Relations/Buy Influence/NPC Diplomacy controls in `Together` stages (localized across all 5 languages in `mods/coop/i18n.h`).
- Updated `mods/coop/coop_ui.cpp`:
  - Registered the F9 close `X` button (`0xFFFFFFF2u`) in `g_btn_fn` and `g_btn_native`.
  - Padded `settings_entries()` with `kEmptyRow` so group headers never sit orphaned at the bottom of a Settings page, and disabled `<` / `>` at page boundaries.
  - Switched F9 chat wrapping to pixel-measured `tooltip_wrap::wrap(..., 630.f, 16)`.
  - Placed single-line tooltips for the lobby creation/give row below the button so they never cover the chat log, and showed `"Rivals >"` instead of `"Race >"` when the active stage is `Together`.

## Verification
- `make test` passes (including new `BUG-1623` unit tests in `tests/rivals_tests.cpp` covering `can_change_relations` and all 5-language error strings).
- Wine lab `out/lab/20261202-225209` (`rivals_core`, `rivals_presets`): 2/2 PASS, including live `coop.rivals war 1` and `coop.rivals influence buy` rejections in `All together` mode.
- no-fail-run: reproduced live in `out/ai-playtest/20261202-214950` before the fix and verified live in `out/lab/20261202-225209` after the fix.
