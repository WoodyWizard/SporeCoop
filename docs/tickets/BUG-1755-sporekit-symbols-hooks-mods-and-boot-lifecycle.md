---
id: BUG-1755
title: "SporeKit Core: Synchronize Symbol Tables, Fix Mod Init Failure UAF, Deactivate Live Hook Gates, Guard Null original, Fix probe_add Deadlock/ABI, and Harden Late Boot"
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
related: BUG-0060, BUG-0132, BUG-0398, BUG-0403
---

## Report
Source verification across `sporekit/{symbols,mods,hooks,probe,main,commands}.cpp` confirmed 6 runtime/boot crash and deadlock bugs:
1. **[HIGH - `KIT-01`] Unsynchronized mutation of symbol tables during Steam late boot and `sym.reload` (`sporekit/symbols.cpp:41-45, 131-284`; `sporekit/commands.cpp:159-165, 970-972`; `sporekit/main.cpp:223-238, 312-337`):**
   - `sporekit_boot()` starts `watchdog_thread` (`312`), installs `veh()` (`313`), and starts the TCP console thread (`334`) before `late_boot()` calls `symbols_try_unpacked()` -> `load_build()` (`231`), which mutates `g_syms`, `g_by_addr`, `g_files`, and `g_build` with zero synchronization while background/VEH threads traverse them.
   - At runtime on any build, `sym.reload` (`commands.cpp:159-165`) calls `symbols_load()`, executing `g_syms.clear()` / `g_by_addr.clear()` / `g_files.clear()` unlocked while `veh()`, `watchdog_thread`, and `SK_CMD_ANY_THREAD` commands (`sym`, `sym.find`, `hooks`) read them.
2. **[HIGH - `KIT-04`] `load_into()` frees mod DLL on failed init without dropping queued tasks, grace delay, or shadow file cleanup (`sporekit/mods.cpp:79-91`):**
   - If `sporekit_mod_main()` queues a `run_on_main`/`run_outside_frame` callback or installs hooks then returns `nullptr`, `load_into()` (`80-91`) immediately executes `FreeLibrary(m->module)` without calling `drop_tasks_in(...)`, without `Sleep(kUnloadGraceMs)` when `hooks > 0`, and without `DeleteFileW(m->live_path.c_str())` (unlike `unload_from()` at `125-137`), causing an immediate UAF jump on the next task pump.
3. **[HIGH - `KIT-06`] `live_writer` / `gate_veh` never removes or updates stale gate entries (`sporekit/hooks.cpp:121-185`):**
   - `live_writer()` appends `Gate{entry, trampoline}` to `g_gates[g_ngates++]` (`167-169`) and never deactivates or updates prior slots. `gate_veh()` (`137-144`) scans from index `0` forever: re-hooking an entry redirects threads hitting `0xCC` to the stale first trampoline, and keeping gates permanently active causes `gate_veh` to silently hijack any debugger `int3` breakpoint on runtime-hooked functions.
4. **[MEDIUM - `KIT-12`] `stub_hook()` unconditionally dereferences `original`, crashing when `original == nullptr` (`sporekit/hooks.cpp:65-106`):**
   - `hook_create(..., nullptr)` routes to `stub_hook()` by default (`218-219`), which dereferences `*original` unconditionally at lines 72, 86, 92, 99, and 103.
5. **[MEDIUM - `KIT-15`] `probe_add()` deadlocks across `hook_create`, and `make_stub()` clobbers XMM0-XMM7/`LastError`, omits `FlushInstructionCache`, and leaks 64 KB VA on failure (`sporekit/probe.cpp:36-100`):**
   - `probe_add()` holds `g_mu` across `hook_create()` (`87-99`), which enables the hook before calling `symbols_reverse()`/`logf()`, deadlocking if the probed function fires immediately on any thread.
   - `make_stub()` (`64-83`) saves only `pushad`/`pushfd` before calling C++ `sk_probe_record()`, clobbering SSE `XMM0..XMM7` and `GetLastError()`, never calls `FlushInstructionCache`, and leaks `p->stub` (`VirtualAlloc`) when `hook_create` fails (`95`).
6. **[LOW - `KIT-22`] Boot/reload edge bugs in `sporekit/main.cpp` (`sporekit/main.cpp:158-162, 265-272, 283-286, 335-343`):**
   - In `late_boot_install()` (`265-267`), if hook `a` succeeds and `b` fails, `a` remains installed while `sporekit_boot()` falls through (`339-342`) without setting `g_late_done = true`, running `gamehooks_install()` and `mods_load_all()` twice when `a` fires.
   - `sporekit_boot()` (`283-286`) ignores `GetModuleFileNameW` failure and calls `g_game_dir.resize(g_game_dir.find_last_of(L"\\/"))`, throwing `std::length_error` if `npos`.
   - `h_symbols_build()` (`158-162`) permanently caches `static std::string h` on first call, returning stale/empty strings after `symbols_try_unpacked()` or `sym.reload`.

## Root cause
SporeKit's boot/symbol/hook/mod infrastructure grew incremental features (Steam late boot, parked stubs, live gate patching, `probe`) without shared lock discipline, unified failure teardown, or gate lifetime management.

## Fix
1. Protect `g_syms`, `g_by_addr`, `g_files`, and `g_build` with an `SRWLOCK` (shared lock on reads, `TryAcquireSRWLockShared` inside `veh()` to avoid deadlocking on a fault inside a writer, and exclusive lock only to swap pre-built local containers); return `std::string` by value from `symbols_file_name()`.
2. Extract `unload_from()`'s teardown (`hooks_remove_all`, grace sleep, `drop_tasks_in`, `FreeLibrary`, `DeleteFileW(live_path)`) into a helper called by `load_into()` on failure.
3. Mark each `Gate` active only while `0xCC` is patched (clearing/deactivating atomically after restoring `d[ei] = bytes[ei]` and `FlushInstructionCache`, reusing inactive slots).
4. Guard every `*original` access in `stub_hook()` with `if (original)`.
5. Release `g_mu` around `hook_create()` in `probe_add()`, preserve `GetLastError()` and `XMM0..XMM7` in `make_stub()`/`sk_probe_record()`, call `FlushInstructionCache`, and `VirtualFree(p->stub, 0, MEM_RELEASE)` on failure.
6. In `main.cpp`, remove hook `a` if `b` fails and set `g_late_done = true` on fallthrough, validate `find_last_of != npos`, and refresh `h_symbols_build()` whenever symbols load.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (16/16 live SPORE-lab multi-stage suite (20261210-200837, 20261210-201856), 0 faults).
- Unit/TSan tests for concurrent symbol table reload + lookup, `stub_hook(..., nullptr)`, gate deactivation, and failed mod init task dropping.
- Run `make -j$(nproc) all && make -j$(nproc) test` and SporeKit lab tests (hot-reload, late boot `defer_symbols=1`, `sym.reload`).

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
