---
id: BUG-1758
title: "SporeKit Console, Events & Watchdog: SEH-Safe CmdHeld & g_firing, Thread-Safe frame/kit.cam, Watchdog Error Checks, and Event Handle Leaks"
status: fixed
kind: bug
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
related: BUG-0050, BUG-0347, BUG-0667, BUG-0966, BUG-1016, BUG-1018
---

## Report
Source verification of `sporekit/{console,events,commands,focus,gamehooks,watchdog}.cpp` confirmed 5 concurrency, SEH, and resource-leak bugs:
1. **[HIGH - `KIT-03`] `CmdHeld` RAII counter `g_busy[mod].main` leaks permanently on SEH unwind, breaking mod unload/reload (`sporekit/console.cpp:186-232, 297-325, 367-389, 417-428, 526-539`):**
   - Executing a mod command on the main thread increments `g_busy[cc.mod].main++` via local `CmdHeld`. Under MinGW DWARF2 EH, any Win32 SEH unwind caught by Spore skips `~CmdHeld()`, and `running_cut()` (`307-314`) answers the client without releasing `g_busy[mod].main`.
   - Every subsequent `mod.unload`/`mod.reload` hits `commands_wait_idle()` (`217-220`), sets `keep_image = true` (`mods.cpp:110`), and permanently leaks every future shadow DLL image.
2. **[MEDIUM - `KIT-11`] `events.cpp` `g_firing` sticks permanently on SEH unwind, never sweeps cross-event unsubscribes, and omits bounds check (`sporekit/events.cpp:14-69`):**
   - A caught SEH fault inside `SK_EV_FRAME`/`SK_EV_OVERLAY` unwinds past `g_firing--` (`66`), leaving `g_firing >= 1` forever so `sweep()` never runs again.
   - Unsubscribing from `evB` during `fire(evA)` defers `sweep(evB)` because `g_firing > 0`, and `fire(evA)` only sweeps `evA` (`68`).
   - `fire()` omits `if (event < 0 || event >= SK_EV_COUNT) return;`.
3. **[MEDIUM - `KIT-17`] `SK_CMD_ANY_THREAD` commands `frame` and `kit.cam` race with main-thread state and dereference game pointers off-thread (`sporekit/commands.cpp:114-119, 655-659, 961, 1013`; `sporekit/focus.cpp:155-163, 211-215, 268-274, 462-466`; `sporekit/gamehooks.cpp:320-354`):**
   - `frame` runs on the TCP console thread, reads/writes non-atomic `g_frame_target`, and dereferences raw game pointers in `frame_limit_field()` without `readable()` off-thread.
   - `kit.cam` reads and resets non-atomic 64-bit counters and floats in `drawn_view_text()` concurrently with `drawn_view_measure()` on the main thread.
4. **[MEDIUM - `KIT-18`] Watchdog ignores `GetThreadContext` failure, omits `exp->Name != 0` check in `module_of()`, and suspends unfocused main thread on symbol-less builds (`sporekit/watchdog.cpp:30-46, 117-128, 344-367`):**
   - `thread_snapshot()` (`117`) ignores `GetThreadContext()`'s `BOOL` return, dumping zeroed registers on failure.
   - `module_of()` (`44-45`) does not check `if (!exp->Name)`, returning `"MZ..."` DOS header bytes for ordinal-only export tables.
   - On builds where symbols fail to load (`App::Canvas::Tick` unhooked so `g_loop_ticks == 0`), `watchdog_thread` (`362-367`) logs `"while the game window has the focus"` and suspends the main thread after 30 s without checking `IsIconic(w)` / `GetForegroundWindow() != w`.
5. **[LOW - `KIT-19`] Kernel Event handle leaks on timeout in `command_exec_line`, `c_shot`, and `c_test_stackheap` (`sporekit/console.cpp:391-439`; `sporekit/commands.cpp:339-353, 685-715`):**
   - `Req` (`console.cpp:391-397`) has no destructor closing `req->ev`, and `c_shot`/`c_test_stackheap` capture raw `HANDLE` without closing on wait timeout -> permanent kernel Event handle leak per timeout.

## Root cause
SEH stack unwinds skip MinGW C++ destructors in `console.cpp` and `events.cpp`; diagnostic commands and watchdog helpers lacked thread-safety, error checking, and RAII handle ownership.

## Fix
1. Store `{SkMod* mod, bool held}` in `RunningCmd`, release the hold inside `running_cut()` (and disarm `held.held` before `running_end`), and wrap main-thread `command_exec_line` calls with `running_begin`/`running_end`.
2. Track active firing frames in `events.cpp` with stack-pointer cut-off recovery, keep a dirty bitmask of events needing `sweep()`, and bounds-check `event` in `fire()`.
3. Make `g_frame_target` atomic, cache or move `frame`/`kit.cam` to `SK_CMD_MAIN_THREAD` (or synchronize `g_drawn_*` and guard `frame_limit_field()`).
4. Check `GetThreadContext()` return in `thread_snapshot()`, check `if (!exp->Name) return "?";` in `module_of()`, and check `!w || IsIconic(w) || GetForegroundWindow() != w` before `dump_main_stack("no frames")` when `frame_index() > 0`.
5. Close `ev` in `~Req()` and use a shared RAII `SharedEvent` in `c_shot` and `c_test_stackheap`.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (16/16 live SPORE-lab multi-stage suite (20261210-200837, 20261210-201856), 0 faults).
- Unit tests for `events.cpp` cross-event unsubscribe and bounds check, `Req` / `SharedEvent` timeout cleanup, and `CmdHeld` recovery after simulated cut-off.
- Run `make -j$(nproc) all && make -j$(nproc) test` and SporeKit lab console/watchdog checks.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
