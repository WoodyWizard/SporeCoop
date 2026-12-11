---
id: BUG-1759
title: "UI, Overlays & Input: Fix UTFWin Refcount Leaks & g_cache UAF, Guest Lineage/Report Overlap, Toast Slide-In Regression, Locked Click/Edit, 800x600 Clip, Esc Latch, and sui Null Checks"
status: fixed
kind: bug
stage: All
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, UI, i18n, GameFixes, SporeKit, Loader & Updater, Wave 1 + Wave 2 Verified)
role: both
versions: 0.8.7.2
fixed_in: 0.8.7.3
branch: main
commits: 74d67ba3
tests: make test, rivals_cell, rivals_creature, rivals_tribe, rivals_civ, rivals_space, adventure_duo, adv_editor
switch:
signature:
docs:
related: BUG-0482, BUG-0765, BUG-1025, BUG-1477, BUG-1693, BUG-1694
---

## Report
Source verification of `mods/coop/{coop_ui,notify,mouse,sui}.cpp` confirmed 7 UI lifetime, layout, animation, and input bugs:
1. **[HIGH - `UI-01`] Native UTFWin button & drawable refcount leak on every menu/stage visit + `g_cache` stale-pointer UAF hazard (`mods/coop/coop_ui.cpp:316-364, 3055-3070, 3504-3505, 4146-4147`; `mods/coop/sui.cpp:292-333`):**
   - `sui::button_like()` calls `new_button()` (`add_ref` = 1) and `sui::add_child()` adds the parent's ref (`refs == 2`). Neither `ensure_menu_button()` (`316-364`) nor `pause_menu_tick()` (`3055-3070`) calls `sui::release(b)` (nor releases `g_menu_drawable`), leaking native `WinButton` and `SporeStdDrawable` objects on every Galaxy Menu and stage visit.
   - `refresh_static_labels()` (`3504-3505`) calls `text(g_menu_btn, ...)`, inserting `g_menu_btn` into `g_cache` without erasing it when the menu closes (`299`); once `g_menu_btn` is properly released, `widgets_state()` (`4146-4147`) and `refresh_lobby()` (`1900-1902`) dereference freed `g_menu_btn` via `sui::visible(w)` (UAF).
2. **[HIGH - `UI-02`] Lobby bottom-row UI overlap: Guest `D.lineage_btn` collides with `D.rask`, `D.rsend`, and `D.rnosend` (`mods/coop/coop_ui.cpp:1411, 1499-1512, 2183-2190, 3629-3636`):**
   - `refresh()` (`3631`) shows `D.lineage_btn` at `{260, 558, 720, 590}` whenever `lb >= 0`, without checking whether a host report prompt (`asked != 0`) is active at `{40..720, 558..592}` (`2184-2189`). All four controls render on top of each other and `D.lineage_btn` intercepts clicks.
3. **[HIGH - `UI-05`] Toast slide-in animation regression (`BUG-1694`): 1-frame snap to `x_in`, then teleport back off-screen on frame 2 for every standalone toast (`mods/coop/notify.cpp:45, 223-269`):**
   - When `g_toasts` empties, `animate()` returns early (`226`) without resetting `g_last_anim_at = 0.0`.
   - When a new toast arrives > 1.0 s later, frame 1 sees `after_stall == true` (`232`), skips line 238 because `(now - t.t0) <= kIn`, sets `k = 1.f` (`248`, snapping to `x_in`), and updates `g_last_anim_at = now`. Frame 2 sees `after_stall == false` and computes `k ~= 0.34`, teleporting the toast back off the right edge and replaying the slide-in.
4. **[MEDIUM - `UI-09`] `locked_click_tick()` triggers disabled buttons under input lock/modals, and `locked_edit_tick()` captures clicks behind open dropdowns (`mods/coop/coop_ui.cpp:572, 609-618, 691-705`):**
   - `locked_click_tick()` checks `sui::visible(w)` (`572, 610`) without checking `sui::kFlagEnabled`, firing disabled button handlers under modal/input lock.
   - `locked_edit_tick()` (`691`) omits `!g_dd_open`, arming `D.chat_edit` through an open Saved Co-op Worlds dropdown.
5. **[MEDIUM - `UI-10`] `place_window()` ignores UTFWin `real_area` and clips the F9 dialog footer off-screen at 800x600 (`mods/coop/coop_ui.cpp:102, 277-287, 1162-1164`):**
   - `kH = 660` (`102`) puts `D.report_btn` at `y=602..634`. `place_window()` uses `H->screen_size()` instead of `sui::real_area(sui::main_window())` and sets `y = max(0, (sh - 660) / 2)`, clipping the footer off-screen whenever `sh < 660` (e.g., 800x600).
6. **[MEDIUM - `UI-14`] `mouse.cpp`: `g_swallow_keyup[VK_ESCAPE]` latches across focus loss, swallowing the next legitimate Escape release/char; `install(nullptr)` clobbers `g_wnd` (`mods/coop/mouse.cpp:55-90, 101-107`):**
   - Closing F9 with Escape sets `g_swallow_keyup[VK_ESCAPE] = true` (`57-58`). Alt+Tabbing before keyup leaves the flag set; on return, a legitimate non-repeat `WM_KEYDOWN` where `g_key_fn` returns `false` never clears `g_swallow_keyup[m->wParam]`, swallowing its `WM_CHAR` (`84`), repeats (`62`), and `WM_KEYUP` (`69-74`).
   - Also `install()` (`103`) overwrites `g_wnd = (HWND)game_window;` before checking `if (g_hook || !g_wnd) return;`.
7. **[LOW - `UI-19`] `sui.cpp`: Missing null checks after `utf_new()` in `copy_info`/`std_drawable_with_icon` and on `Win w` in `add_handler` (`mods/coop/sui.cpp:457-458, 474-475, 551-562`):**
   - Under 32-bit OOM, `utf_new(0x98)` (`457`) or `utf_new(0x160)` (`474`) returns `nullptr` and immediately invokes native constructors on `nullptr` (unlike `std_drawable_9slice()` at `527-529`). `add_handler()` (`551-556`) calls `vcall<void>(w, 0x104 / 4, p)` without `if (!w) return nullptr;`.

## Root cause
Incremental UI additions (`BUG-1477`, `BUG-1694`) and native UTFWin wrappers missed refcount release symmetry, mutually exclusive row gating, toast idle reset, enabled/dropdown checks, and null guards.

## Fix
1. Call `if (sui::g_release_fix) sui::release(b);` after `sui::add_child` at `coop_ui.cpp:338` and `3069`, release `g_menu_drawable` after `set_drawable`, and update `g_menu_btn` via `sui::set_caption()` directly instead of `text()`/`g_cache`.
2. Move `D.lineage_btn` visibility gating into `refresh_lobby()` and hide it whenever `asked != 0`.
3. In `notify.cpp`, reset `g_last_anim_at = 0.0` whenever `g_toasts` becomes empty and in `shutdown()`, and only snap `k = 1.f` when `after_stall && (now - t.t0) > kIn` (with `t.t0 = now - kIn`).
4. Add `&& (sui::flags(w) & sui::kFlagEnabled)` in `locked_click_tick()` (`572, 610`) and `&& !g_dd_open` in `locked_edit_tick()` (`691`).
5. Use `sui::real_area(sui::main_window())` (fallback `H->screen_size()`) in `place_window()`, and compact vertical footer placement when `sh < kH`.
6. Clear `g_swallow_keyup[m->wParam] = false;` in `mouse.cpp` on any non-repeat `WM_KEYDOWN` not consumed by `g_key_fn`, and check `if (!game_window) return;` before assigning `g_wnd` in `install()`.
7. Check `if (!d) return nullptr;` after `utf_new()` in `copy_info()` and `std_drawable_with_icon()` (handling null at line 510), and add `if (!w) return nullptr;` in `sui::add_handler()`.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (16/16 live SPORE-lab multi-stage suite (20261210-200837, 20261210-201856), 0 faults).
- Unit tests for toast slide-in timing after >1 s idle gap, `mouse.cpp` focus-loss Escape latch, and `ui_golden` layout check for Guest Cell + active report prompt and 800x600 viewport.
- Run `make -j$(nproc) all && make -j$(nproc) test` and `ui_golden` / `ui_toast` lab tests.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
