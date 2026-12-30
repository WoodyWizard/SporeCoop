---
id: BUG-2240
title: Click-through IgnoreMouse caption modal blocks F9 locked clicks and typing
status: fixed
kind: bug
stage: All
reported: 2026-12-29
source: Live lab runs 20261229-220013 (vote_caption) and 20261229-220932 (chat_caption)
role: host,guest
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/coop-815-integration
commits: 27dab511
tests: tests/core_tests.cpp, tests/ui_input_tests.cpp, vote_caption, chat_caption, chat_pause
signature: "modal_occludes_point rejects F9 locked click/typing under CRG_ClaimNest fl=0x53"
docs:
related: BUG-0273, BUG-0482, BUG-1962, BUG-2235, BUG-2236
---

## Report
While a game caption such as `CRG_ClaimNest` plays (holding Spore's input lock), clicking "I'm ready" on a vote prompt or clicking the F9 chat input box and typing fails completely on both host and guest (`locked_clicks=0`, `chatedit=''`). Caught live in `out/lab/20261229-220013` (`vote_caption`) and `out/lab/20261229-220932` (`chat_caption`).

## Root cause
Observed via live memory inspection of `cWindowManager +0x82C` during `CRG_ClaimNest` vs "game saved" on lane 2:
- `CRG_ClaimNest` installs modal `0x0EDA2BE0` (`id=0xFFFFFFFF`, `fl=0x53`: `kFlagVisible=0x01 | kFlagEnabled=0x02 | kFlagIgnoreMouse=0x10 | kFlagAlwaysInFront=0x40`, `drw=0x00000000`, `screen_rect=[0, 0, 1440, 1080]`), a full-screen click-through letterbox wrapper.
- By contrast, a real interactive modal like "game saved" has `fl=0x43` (`kFlagIgnoreMouse == 0`) with its own compact dialog rect `[530, 532, 909, 548]`.
- Commit `bc3d29ad` added `modal_occludes_point()` in `mods/coop/coop_ui.cpp` checking only `modal_rect_contains_point(cx, cy, mr...)` without inspecting `sui::flags(modal)`. As a result, full-screen `kFlagIgnoreMouse` caption containers occluded every point inside F9, blocking both locked fallback clicks (`BUG-0273`) and locked typing (`BUG-0482`).

## Fix
- Added pure helper `coop_ui::modal_window_occludes_point(cx, cy, win_flags, x1, y1, x2, y2)` in `mods/coop/coop_ui.h` that returns `false` when `kFlagVisible (0x01)` is clear or `kFlagIgnoreMouse (0x10)` is set, and otherwise delegates to `modal_rect_contains_point`.
- Updated `modal_occludes_point()` in `mods/coop/coop_ui.cpp` to traverse the live modal subtree (`modal_occludes_tree`, bounded by depth 16 and 128 nodes, gated on `gamefixes::modal_alive`), skipping `D.root`, hidden subtrees, and click-through containers themselves while still checking visible interactive descendants (`!(fl & kFlagIgnoreMouse)`) so real native dialog boxes nested inside click-through modal wrappers remain protected.
- Added unit tests in `tests/core_tests.cpp` and `tests/ui_input_tests.cpp`.
- switch: none (unconditional flag check in `modal_occludes_tree` / `modal_window_occludes_point`; existing locked-click fallback remains gated by `core.ui_mouse`).

## Verification
- FAIL before fix: `out/lab/20261229-220013` (`vote_caption` FAIL: guest click on "I'm ready" during `CRG_ClaimNest` never entered `locked_pending`, `locked_clicks=0`) and `out/lab/20261229-220932` (`chat_caption` FAIL: click on F9 `chatedit` during `CRG_ClaimNest` dropped on both guest and host, `chatedit=''`).
- PASS unit check: `tests/core_tests.cpp` and `tests/ui_input_tests.cpp` (ASan+UBSan).
- PASS live lab: `out/lab/20261229-224514` (`chat_caption` OK 71 s, `vote_caption` OK 57 s, `chat_pause` OK 43 s; 3/3 passed, 0 faults, 0 log gates).

## History
- 2026-12-29: opened from live lab runs `20261229-220013` and `20261229-220932`.
- 2026-12-29: fixed in `27dab511` and verified live in `out/lab/20261229-224514`.
- 2026-12-30: released in 0.8.16.
