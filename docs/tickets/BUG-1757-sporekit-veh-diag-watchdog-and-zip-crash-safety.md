---
id: BUG-1757
title: "SporeKit Crash & Diag Safety: Fix VEH Region/Guard Bounds, build_name/g_gpu/g_mod_fault/g_so_t Races, DbgHelp Loader-Lock Deadlock, Zip CRC Race, and Lock/ThreadFlag Order"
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
related: BUG-0056, BUG-0115, BUG-0956, BUG-1028, BUG-1520
---

## Report
Source verification of `sporekit/{exceptions,diag,watchdog,zip,log}.cpp` confirmed 7 crash-handler and diagnostic thread-safety bugs:
1. **[HIGH - `KIT-05`] `veh()` stack scan reads past committed region end when `esp` is unaligned near region boundary (`sporekit/exceptions.cpp:260-276`):**
   - Line 268 sets `end = (const uint32_t*)((const uint8_t*)mbi.BaseAddress + mbi.RegionSize)` and line 270 loops `q < end`. If `esp` is unaligned 1-3 bytes below `end`, `q < end` is true and `*q` reads 4 bytes across into reserved/`PAGE_NOACCESS` memory, triggering a nested AV ignored by `SK_TF_IN_EXC` and dropping the crash record and `offstack_check()`.
2. **[HIGH - `KIT-07`] Data race and heap UAF in `build_name()` (`static std::string`) and `g_gpu` across crash/watchdog/main threads (`sporekit/diag.cpp:27-42, 83-109, 184, 193, 943, 998`):**
   - `build_name()` mutates function-local `static std::string name` unlocked and returns `name.c_str()`, while called concurrently from main, watchdog, crashing, and report threads -> heap buffer reallocation UAF.
   - `g_gpu` (`83, 107`) is written on the main thread while `diag_env()` (`193`) reads it unlocked from watchdog/crash threads.
3. **[HIGH - `KIT-08`] `write_minidump()` takes Loader Lock during crash + unlocked `MiniDumpWriteDump` + `exit_report()` race on `g_crashed` (`sporekit/diag.cpp:341-362, 817-840`):**
   - `write_minidump()` (`344`) lazily calls `LoadLibraryW(L"dbghelp.dll")` during a crash (never freeing it). If the faulting thread crashed holding the Loader Lock, `crash_report_thread` deadlocks until the 15 s timeout and writes no minidump.
   - `exit_report()` (`819-828`) uses non-atomic `if (g_crashed.load()) return; ... g_crashed++;` and `write_minidump()` has no mutex serializing `MiniDumpWriteDump` (not thread-safe in DbgHelp).
4. **[MEDIUM - `KIT-09`] Missing `PAGE_GUARD` check in `module_return_address()` and `watchdog_stack_here()`, plus 1-byte underflow in `exe_return_address()` (`sporekit/exceptions.cpp:30-41, 53-57`; `sporekit/watchdog.cpp:248-253`):**
   - Both `module_return_address()` (`exceptions.cpp:34`) and `watchdog_stack_here()` (`watchdog.cpp:249`) accept `PAGE_EXECUTE*` without rejecting `PAGE_GUARD`, triggering `STATUS_GUARD_PAGE_VIOLATION` on guard pages.
   - `exe_return_address()` (`exceptions.cpp:53, 57`) checks `v < lo + 6` then reads `c[-7]`, underflowing 1 byte before `.text` when `v == lo + 6`.
5. **[MEDIUM - `KIT-10`] Data races on `g_mod_fault_text` and non-atomic 64-bit `volatile double g_so_t` (`sporekit/exceptions.cpp:109-124, 222-228, 324-328, 512-515, 530`):**
   - Concurrent faulting threads race writing `g_mod_fault_text` (`325-327`), and `exceptions_pump()` (`512-515`) resets `g_mod_fault.exchange(false)` before `memcpy(t, g_mod_fault_text, ...)`.
   - `static volatile double g_so_t = -1;` (`113, 117, 227, 530`) is a torn 64-bit read/write on 32-bit x86 with no acquire/release ordering against `g_so_er`/`g_so_ctx`/`g_so_tid`.
6. **[MEDIUM - `KIT-14`] Non-thread-safe lazy CRC-32 table initialization in `zip.cpp` silently corrupts ZIP archives (`sporekit/zip.cpp:9-23`):**
   - `crc32()` initializes `static uint32_t table[256]` via `if (!table[1])`; `table[1]` becomes non-zero on iteration 1 while `table[2..255]` are still zero, corrupting CRCs on concurrent `zip_write()` calls.
7. **[LOW - `KIT-21`] Inverted RAII order of `std::lock_guard` and `ThreadFlag` leaves BUG-0115 re-entry deadlock window (`sporekit/log.cpp:141-142, 174-175, 196-197, 211-212`; `sporekit/exceptions.cpp:78-79, 372-373, 489-490, 527-528, 559-560`):**
   - All 9 sites declare `std::lock_guard<std::mutex> lk(g_mu)` before `ThreadFlag tf(...)`, so `~ThreadFlag()` clears the re-entry guard before `~lock_guard()` unlocks `g_mu` (and `lock()` runs before `tf` sets the flag).

## Root cause
Crash/diagnostic helpers evolved across threads without atomic publication, preloaded DbgHelp, strict byte-boundary checks, or proper RAII guard ordering.

## Fix
1. In `veh()` (`exceptions.cpp:270`), test `(uintptr_t)q <= end_addr && end_addr - (uintptr_t)q >= sizeof(uint32_t)`.
2. Reject `PAGE_NOACCESS | PAGE_GUARD` in `module_return_address()` and `watchdog_stack_here()`; change `v < lo + 6` to `v < lo + 7` in `exe_return_address()`.
3. Protect `g_gpu` with a mutex; return `std::string` internally for `build_name()` and publish an atomic immutable pointer / fixed buffer for the C ABI `host->build_name()`.
4. Preload `dbghelp.dll` and resolve `MiniDumpWriteDump` once in `diag_install()`, serialize `write_minidump()` with a mutex, and use `compare_exchange_strong` on `g_crashed` in `exit_report()`.
5. Synchronize `g_mod_fault_text` with a 3-state atomic handshake (`idle/writing/ready`), and publish stack-overflow fields via an atomic `g_so_ready` release/acquire flag.
6. Replace lazy `table[256]` in `zip.cpp` with a `constexpr` or C++11 thread-safe `static const std::array<uint32_t, 256>`.
7. Declare `ThreadFlag tf(...)` BEFORE `std::lock_guard<std::mutex> lk(g_mu)` at all 9 sites in `log.cpp` and `exceptions.cpp`.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (16/16 live SPORE-lab multi-stage suite (20261210-200837, 20261210-201856), 0 faults).
- Unit tests + TSan/ASan covering concurrent `zip_write`, `build_name`, `veh` unaligned boundary scan (`kit.test.vehedge` extended with `esp = end - 2`), `kit.test.logfault`, and `kit.test.excfault`.
- Run `make -j$(nproc) all && make -j$(nproc) test`.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
