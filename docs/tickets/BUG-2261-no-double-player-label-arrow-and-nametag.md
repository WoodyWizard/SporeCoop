---
id: BUG-2261
title: Simultaneous double player label (clamped world nametag plus off-screen edge arrow)
status: fixed
kind: bug
stage: All
reported: 2026-12-31
source: YouTube playthrough audit (yZVymRQZivs)
role: host,guest
versions: 0.8.16 (7119e63c)
fixed_in: 0.8.17
branch: fix-0817-ui-vote
commits: 562a27cc
tests: make test, tests/ui_input_tests.cpp
signature: "off-screen player shows both edge arrow and edge-clamped world nametag simultaneously"
docs:
related: BUG-0949
switch: hud.no_double_player_label
---

## Report
During the YouTube co-op playthrough audit (`yZVymRQZivs`, item W1A-16), an off-screen partner near the left or bottom edge of the viewport displayed two overlapping labels at the same time: the off-screen edge arrow (`RE4ERKA 11 m`) and a second world-space nametag clamped onto the screen border.

## Root cause
1. `mods/coop/coop.cpp` queued `pfind::tag("player", p.id, ...)` after `world_to_screen()` without checking whether the projected screen coordinates were actually inside `[0, sw) x [0, sh)`.
2. `mods/coop/find.cpp` (`g_edge_fix`) clamped off-screen tag positions (`x < 0`, `y < 0`, etc.) back onto the viewport edge (`x = 0.f`), pulling an off-screen player's nametag back onto screen.
3. Because the nametag projected `p.y + h` while `draw_arrows()` projected `p.y`, a partner near the screen edge could trigger an off-screen arrow and a clamped world tag simultaneously with no per-frame mutual exclusion in `labels_flush()`.

## Fix
- Added portable helpers `pfind::screen_point_in_bounds(sx, sy, sw, sh)` and `pfind::PlayerLabelDeduper` in `mods/coop/find.h`.
- Added `COOP_FIX("hud.no_double_player_label", "BUG-2261", g_no_double_label_fix, ...)` in `mods/coop/find.cpp`:
  - `draw_arrows()` records every player `id` that gets an off-screen edge arrow this frame (reset in `labels_begin()`).
  - `pfind::tag()` rejects `"player"` tags when the player `id` already has an off-screen arrow this frame or when raw projected coords lie outside `[0, sw) x [0, sh)`, BEFORE `g_edge_fix` clamping runs.
  - `labels_flush()` enforces defense-in-depth 1:1 mutual exclusion so any `"player"` tag whose `id` received an arrow is skipped even if queued out of order.
- Updated `mods/coop/coop.cpp` to gate `pfind::tag("player", ...)` and `g_diag_ui.tags_drawn` on `pfind::screen_point_in_bounds(sc[0], sc[1], sw, sh)` and `!pfind::has_arrow_this_frame(p.id)`.
- Added unit test `test_bug2261_no_double_player_label` in `tests/ui_input_tests.cpp` verifying off-screen left/bottom edge players get only an arrow and on-screen players get only a nametag.
- switch: `hud.no_double_player_label` (`coop.fix hud.no_double_player_label off` restores legacy behavior without arrow/tag mutual exclusion).

## Verification
- PASS unit check: `tests/ui_input_tests.cpp` (`test_bug2261_no_double_player_label`), `tests/fixes_tests.cpp`, and `make test` / `make test-win` (ASan+UBSan, TSan, fuzz, lint, and Windows unit binaries all pass with 0 failures).
- no-fail-run: live Wine lab tests are deferred to post-merge integration by the lead agent; unit tests verify both `hud.no_double_player_label` enabled and disabled behavior across left/bottom off-screen and on-screen boundary cases.

## History
- 2026-12-31: opened from YouTube playthrough audit (`yZVymRQZivs`, W1A-16).
- 2026-12-31: fixed in `562a27cc` on branch `fix-0817-ui-vote`.
- 2026-12-31: released in 0.8.17.
