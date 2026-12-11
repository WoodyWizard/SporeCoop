---
id: BUG-1756
title: "SporeKit D3D9 & Windowing: Guard h_Reset/h_CreateDevice/h_SwapPresent Lifecycles, Fix WndProc Subclass Race, and Unlock Surfaces on Screenshot OOM"
status: fixed
kind: crash
stage: All
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, UI, i18n, GameFixes, SporeKit, Loader & Updater, Wave 1 + Wave 2 Verified)
role: both
versions: 0.8.7.2
fixed_in: 0.8.7.3
branch: main
commits: 3ac8524b
tests: make test, rivals_cell, rivals_creature, rivals_tribe, rivals_civ, rivals_space, adventure_duo, adv_editor
switch:
signature:
docs:
related: BUG-0865, BUG-1024, BUG-1026, BUG-1537
---

## Report
Source verification of `sporekit/d3d9hook.cpp`, `sporekit/focus.cpp`, and `sporekit/reportshot.cpp` confirmed 4 D3D9/HWND lifecycle bugs:
1. **[HIGH - `KIT-02`] `h_Reset` fires `SK_EV_DEVICE_RESET` on failed `Reset`, misses `dev == g_dev` and `overlay_cut_off()`; `h_CreateDevice` clobbers `g_dev` on late dummy devices (`sporekit/d3d9hook.cpp:769-797, 821-848`):**
   - While minimized/Alt+Tabbed, `h_Reset` fires `SK_EV_DEVICE_LOST` (`773`), `o_Reset` fails with `D3DERR_DEVICELOST`, and line 793 unconditionally fires `SK_EV_DEVICE_RESET` even when `FAILED(hr)`, prematurely clearing `g_device_lost`.
   - `h_Reset` never checks `if (dev != g_dev)` and never calls `overlay_cut_off()` before `o_Reset`; if an `SK_EV_OVERLAY` SEH unwind left `g_ov_bb` held, `o_Reset` fails with `D3DERR_INVALIDCALL`.
   - `h_CreateDevice` (`829-847`) unconditionally overwrites `g_dev = *out` and `g_hwnd`. A late-injected overlay (OBS, Discord, RTSS) creating a 1x1 hidden probe device replaces `g_dev` with a dummy pointer that is immediately `Release()`d, permanently halting all `dev == g_dev` mod/overlay ticks.
2. **[MEDIUM - `KIT-13`] `focus_attach_window()` WndProc subclass race and missing unsubclass on window replacement (`sporekit/focus.cpp:472-479`):**
   - Line 477 executes `o_WndProc = (WNDPROC)SetWindowLongPtrW(g_sub_hwnd, GWLP_WNDPROC, (LONG_PTR)h_WndProc);`, activating `h_WndProc` before `o_WndProc` is written (a synchronous message or `0` return invokes `CallWindowProcW(nullptr, ...)`).
   - Replacing `g_sub_hwnd` with a new `HWND` never restores the old window's `GWLP_WNDPROC`, dispatching future messages on the old window to the new window's `o_WndProc` (or recursing infinitely).
3. **[MEDIUM - `KIT-16`] OOM after `sys->LockRect()` skips `UnlockRect()`, leaking locked D3D9 surfaces/COM refs and hanging `c_shot` (`sporekit/d3d9hook.cpp:411-432`; `sporekit/reportshot.cpp:359-373`):**
   - `capture_if_requested()` (`d3d9hook.cpp:411-424`) allocates `std::vector<uint8_t> rgb(...)` after `sys->LockRect()` without `try/catch`; `std::bad_alloc` under 32-bit VA pressure skips `UnlockRect()`, leaks `sys`/`rt`/`bb` COM refs (breaking `Reset`), and skips `done()` (hanging `c_shot` for 15 s).
   - `report_shot_on_present()` (`reportshot.cpp:359-369`) resizes `j->bgrx` after `sys->LockRect()`; on `std::bad_alloc`, `catch (...)` skips `sys->UnlockRect()` before releasing `sys`.
4. **[LOW - `KIT-20`] `h_SwapPresent` leaks `IDirect3DDevice9` COM reference when `on_frame_begin_present` unwinds via SEH (`sporekit/d3d9hook.cpp:745-767`):**
   - Line 752 calls `sc->GetDevice(&dev)`, line 755 calls `on_frame_begin_present()`, and line 756 calls `dev->Release()`. Any caught SEH unwind inside the frame skips `dev->Release()`, leaking a COM reference on the device.

## Root cause
D3D9 device hooks and screenshot readback paths did not guard against secondary probe devices, failed `Reset`, SEH unwinds, or `std::bad_alloc` between `LockRect` and `UnlockRect`.

## Fix
1. In `h_Reset`: return `o_Reset(dev, pp)` immediately if `dev != g_dev`, call `overlay_cut_off()` before `o_Reset`, and guard `fire(SK_EV_DEVICE_RESET, dev)` with `if (SUCCEEDED(hr))`.
2. In `h_CreateDevice`: when `g_dev` is already bound to a visible game window, ignore tiny/hidden probe devices (`!pp || pp->BackBufferWidth < 64 || pp->BackBufferHeight < 64`).
3. In `focus_attach_window()`: restore the prior `g_sub_hwnd`'s `GWLP_WNDPROC` first, read `GetWindowLongPtrW` and publish `o_WndProc` atomically before `SetWindowLongPtrW`, reject double-subclassing (`cur == h_WndProc`), and fall back to `DefWindowProcW` if null.
4. Allocate `rgb` / `j->bgrx` before `sys->LockRect()` (and track `locked` for cleanup), wrapping `capture_if_requested()` in `try/catch (const std::bad_alloc&)` so `UnlockRect()`, `Release()`, and `done(false, "out of memory")` always run.
5. In `h_SwapPresent`: compute `ours = (dev == g_dev)` and call `dev->Release()` before `on_frame_begin_present()`.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (16/16 live SPORE-lab multi-stage suite (20261210-200837, 20261210-201856), 0 faults).
- Unit tests for screenshot OOM cleanup and dummy-device filtering logic.
- Live SporeKit tests (`kit.test.presentfault`, `shot`, fullscreen Alt+Tab / resolution Reset cycles).

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
