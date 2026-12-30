---
id: BUG-2239
title: Civ guest_editors leaks stale g_own_open across session end after editor return
status: fixed
kind: bug
stage: Civ
reported: 2026-12-29
source: Live lab run 20261229-193111 (civ_own_money_adopt_editor)
role: guest
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/coop-815-integration
commits: 29df65b7
tests: tests/civ_tests.cpp, civ_own_money_adopt_editor, own_editor_civdrop
signature: "lifecycle: residual session state after reset (left): civ.guest_editors 1"
docs:
related: BUG-1298, BUG-2139, BUG-2218
---

## Report
When a guest in Civilization stage (`creature.mode own`) opens and closes their own building/vehicle design editor, returns to Civilization, and then leaves the co-op session within 10 seconds of returning, `civ.guest_editors` retains stale `g_own_open = true` across session reset. This leaves `offline_own()` active after disconnect into solo play and triggers `lifecycle: residual session state after reset (left): civ.guest_editors 1 (BUG-1998)` (caught live by `civ_own_money_adopt_editor` in `out/lab/20261229-193111`).

## Root cause
Observed in `mods/coop/civ_editors.cpp` and `out/lab/20261229-193111/civ_own_money_adopt_editor.guest.game.log`:
1. `h_Apply` and `h_CivMsg` never cleared `g_own_open` after consuming the returned editor result; `tick()` kept `g_own_open = true` for a 10-second `now - g_own_back_at > 10.0` grace timer after returning to `modes::kCiv`.
2. When `designs::g_own_offline_fix` (BUG-1298) is enabled, `civedit::reset()` returned early without clearing `g_own_open` even when the editor had already returned to Civilization and its result had already been processed or settled.

## Fix
Extracted `civlogic::OwnEditorReturnGuard` into `mods/coop/civ_logic.h` and wired `mods/coop/civ_editors.cpp` to use it:
- `h_Apply` (on design editor return) and `h_CivMsg` (on outfitter return) call `mark_return_handled()`, so `tick()` clears `open` immediately once back in Civilization.
- `on_session_reset(keep_offline, now)` still preserves `open = true` when the session ends while the guest is inside or entering the editor (preserving BUG-1298 `own_editor_civdrop`), or within 1 second of entering Civ before an unhandled return arrives, while clearing `open` whenever the editor has already returned and been handled or settled back in Civ.
- Added unit tests covering all five transitions in `tests/civ_tests.cpp`.

## Verification
- FAIL before fix: `out/lab/20261229-193111` (`civ_own_money_adopt_editor`: `lifecycle-residual` gate failed with `civ.guest_editors 1` on guest disconnect 7.86 s after returning from building editor).
- PASS unit check: `tests/civ_tests.cpp` (`OwnEditorReturnGuard`, ASan+UBSan).
- PASS live lab: `out/lab/20261229-200729` (`civ_own_money_adopt_editor`: OK in 85 s, 0 faults, 0 lifecycle-residual warnings; `own_editor_civdrop` gameplay verified BUG-1298 offline return with `own_open=0` after return to Civ and 0 faults).

## History
- 2026-12-29: opened from live lab run `20261229-193111` (BUG-2139 verification).
- 2026-12-29: fixed in `29df65b7` via `civlogic::OwnEditorReturnGuard` and verified live in `out/lab/20261229-200729`.
- 2026-12-30: released in 0.8.16.
