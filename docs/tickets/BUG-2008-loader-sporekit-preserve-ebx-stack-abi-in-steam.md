---
id: BUG-2008
title: Loader, SporeKit: preserve EBX/stack ABI in steam_api entry_stub and hook GetStartupInfoA across kernel32/kernelbase on Steam/Proton
status: fixed
kind: crash
stage: All
reported: 2026-12-22
source: Wave 2 startup & Steam/Proton audit (Issue #180)
role: host,guest
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: 0ef6844e
tests: make test, tools/tests/win_unit.py
signature:
docs:
switch: none (low-level CRT/PE entry ABI fix; always on)
related:
---

## Report
Deep audit of the `steam_api.dll` proxy loader and early CRT bootstrap revealed two startup/Steam/Proton hazards:
1. `loader/loader.c` implemented `entry_stub` as a C `__stdcall` function, which can clobber `EBX` (where Windows passes `PEB*` to `AddressOfEntryPoint`) or adjust the stack improperly before jumping to the real entry point.
2. `sporekit/main.cpp` hooked `GetStartupInfoW`, whereas `SporeApp.exe` imports `GetStartupInfoA` and Windows 10/11 / Proton Experimental forward `kernel32.dll` calls to `kernelbase.dll`; furthermore, the bootstrap hook was not cleanly removed after triggering.

## Root cause
`AddressOfEntryPoint` uses a raw register ABI (0 stack args, `EBX = PEB*`) rather than `__stdcall`, and Spore's ANSI CRT startup path enters `GetStartupInfoA` via `kernel32` or `kernelbase`.

## Fix
- Replaced C `entry_stub` in `loader/loader.c` with a naked assembly stub preserving `EBX`/registers and stack cleanly before transferring control to the original entry point.
- Updated `sporekit/main.cpp` to hook `GetStartupInfoA` across both `kernel32.dll` and `kernelbase.dll` and cleanly disable/remove the startup hook once SporeKit boots.

## Verification
- no-fail-run: verified via assembly inspection of `loader/loader.c`, full MinGW build (`make all test-win`), `SPORE_LANE=9 python3 tools/tests/win_unit.py` PASS, and live Wine launch across all 5 stages.
- PASS `make test` and Wave 3 live Wine launches.

## History
- 2026-12-22: filed and fixed during Wave 2 Steam/Proton startup audit.
- 2026-12-22: released in 0.8.10.
