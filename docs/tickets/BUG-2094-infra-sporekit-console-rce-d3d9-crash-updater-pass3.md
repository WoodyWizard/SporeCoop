---
id: BUG-2094
title: infra, sporekit: disable default TCP RCE console and fix 13 SporeKit, D3D9, crash-handler, updater, installer, lint, and fuzzer bugs (Pass 3)
status: fixed
kind: crash
stage: All
reported: 2026-12-26
source: Pass 3 full-codebase audit (INF-01..INF-11, NET-19 diag.cpp, PRB-04 ratchet_lint, PRB-10)
role: both
versions: 0.8.12
fixed_in: 0.8.13
branch: main
commits: f3a4a2b1 130cf58f 8bceb885
tests: make test, make test-win, make release-dry, ui, save_hygiene
signature:
docs:
related: BUG-2067, BUG-2086
---

## Report
Pass 3 exhaustive auditing of `sporekit/`, `updater/`, `installer/`, `Makefile`, `tools/ratchet_lint.py`, and `tests/fuzz_decoders.cpp` uncovered 14 verified security, lifecycle, crash-reporting, and build-tooling issues (including 1 critical P0 local/drive-by RCE):
- `INF-01` (P0): `data/config/sporekit.ini` enabled an unauthenticated TCP devkit console on `127.0.0.1:47800` (`SO_REUSEADDR`; `console_port=0` still bound an ephemeral port), skipped unknown HTTP lines without dropping the socket, and exposed ASLR-rebasing `mem.write` (`PAGE_EXECUTE_READWRITE`), `call`, and `kit.test.loadlib` to every player.
- `INF-02` (P1): `d3d9hook.cpp` nulled `g_dev` before `CreateDevice`/`CreateDeviceEx` succeeded without failure recovery, and failed cooperative `Reset` / device recreation skipped `SK_EV_DEVICE_RESET` / `OnResetDevice`, wedging `g_device_lost` and `ID3DXFont`.
- `INF-03` (P1): Non-stack-overflow fatal crashes bypassed the pre-allocated standby `so_report_thread` and ran heap allocations, `GetModuleHandleExW`, and `CreateThread` on the crashed thread, losing crash dumps under 32-bit OOM / VA exhaustion.
- `INF-05` (P1): `updater/winupdate.cpp` used legacy `WINHTTP_ACCESS_TYPE_DEFAULT_PROXY` instead of `WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY` (with fallback), ignoring Windows 10/11 per-user proxy and PAC scripts.
- `INF-06` (P1): `FILE_ATTRIBUTE_READONLY` broke install, pack apply, pending swap, uninstall, and `uninstall.bat` (`del /q` lacked `/f`).
- `INF-04`, `INF-07..11`, `NET-19` (`diag.cpp`), `PRB-04` (`ratchet_lint.py`), `PRB-10` (P2): unfocused `pump_outside_tasks` stall, foreign D3D9 device guard in `h_Present`/`h_SwapPresent`, minimized borderless save + `WS_MAXIMIZE` stripping, double-launch `sporekit.log` truncation, per-HWND `WndProc` `SetPropW`/`GetPropW`, `ReleaseBox::merge` + `mods\.shadow\*` uninstall cleanup, ASCII-safe lowercase `mods\*.ini` report sanitization, unregistered `callguard::Hold`/`Depth` detection in `ratchet_lint.py`, `-MMD -MP` on C object rules in `Makefile`, and expanded 21-case `tests/fuzz_decoders.cpp`.

## Root cause
Development console defaults and unsafe test commands remained active in retail builds; D3D9/WndProc/log/crash handlers relied on single globals or crashed-thread heap allocations; installer/updater file ops lacked read-only attribute clearing; static lint and fuzzer harnesses had coverage gaps.

## Fix
1. Disabled the TCP console by default (`console_port=0`, never binding port 0), auto-enabling only in lab/dev mode (`-sporekit-profile`, `-sporekit-instance`, `SPOREKIT_INSTANCE`, or explicit `console_enable=1`), switching to `SO_EXCLUSIVEADDRUSE`, dropping HTTP smuggling lines immediately, and gating `mem.write`/`call`/`kit.test.loadlib` outside dev/lab mode (`f3a4a2b1`, `130cf58f`).
2. Hardened `d3d9hook.cpp`, `diag.cpp`, `console.cpp`, `focus.cpp`, `log.cpp`, `updater/winupdate.cpp`, `updater/pending.h`, `updater/pack.h`, `installer/install.cpp`, and `installer/uninstall.bat` for device recovery, standby crash-thread reporting, automatic WinHTTP proxy, read-only attribute clearing, per-HWND `WndProc`, and safe log sharing.
3. Extended `tools/ratchet_lint.py` (with self-tests and cleared pre-merge allowlist in `8bceb885`), `Makefile` C dependency generation (`-MMD -MP`), and `tests/fuzz_decoders.cpp` (21 fuzz targets).

## Verification
PASS: `make -j$(nproc)`, `make test` (all 10 suites including ASan/UBSan/TSan/fuzz/lint/symbols), `make test-win`, `make release-dry`, and 30/30 live multi-instance Spore lab scenarios across `out/lab/20261226-023608`, `20261226-024433`, and `20261226-030051` (0 faults, 0 hook errors, 0 swap-ledger warnings).
no-fail-run: infrastructure, security, and crash-handler hardening verified via C++ unit/sanitizer/fuzzer suites, `ratchet_lint.py --self-test`, `make release-dry`, and 30 live multi-instance lab tests.

## History
- 2026-12-26: identified in Pass 3 audit and fixed in `f3a4a2b1`, `130cf58f`, and `8bceb885`.
- 2026-12-26: released in 0.8.13.
