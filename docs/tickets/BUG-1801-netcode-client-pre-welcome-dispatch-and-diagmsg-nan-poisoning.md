---
id: BUG-1801
title: "Netcode & Sync-Check: Client dispatches host messages before MSG_WELCOME (CORE-05) and NaN totals/timestamps poison ClockSync & sync-check OK verdicts (CORE-14)"
status: fixed
kind: bug
stage: All
reported: 2026-12-11
source: Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (4fa2cad9) (CORE-05, CORE-14)
role: both
versions: 0.8.7.4
fixed_in: unreleased
branch: main
commits: 2810c387
tests: make test, unit, smoke
switch:
signature:
docs:
related:
---

## Report
1. CORE-05 (`net/session.cpp:1089`): Client `handle_msg()` has no `!welcomed_` guard, dispatching reordered host packets while `my_id() == 0` and before `cb.connected()`.
2. CORE-14 (`net/diagmsg.h:62,213,458`): `Digest::read` omits `std::isfinite` on `totals` (`compare()` reports false `OK` on `NaN`); `ClockAns::read`/`ClockSync::add` accept `NaN`, poisoning RTT/offset and violating `StrictWeakOrdering` in `std::min_element`.

## Root cause
Verified directly in SporeCoop HEAD `4fa2cad9` (`v0.8.7.4`) source, design specs (`docs/03-gameplay.md`, `docs/07-modes.md`, `docs/08-ui.md`, `docs/09-coop-design.md`, `docs/11-rivals.md`), GOG 2024 `SporeApp.exe` disassembly, and live `SPORE-lab` run `20261211-002953`.

## Fix
Reject all Client messages except `MSG_WELCOME`/`MSG_REJECT` while `!welcomed_` in `Session::handle_msg()`; validate `std::isfinite` in `ClockAns::read`, `ClockSync::add`, `Digest::read`, and fail `compare()` on non-finite totals.

## Verification
- no-fail-run: code/unit-verified Client pre-`WELCOME` message guard and `ClockSync`/`Digest` `NaN`/`Inf` rejection (`CORE-05,14`) covered in `tests/net_tests.cpp` (`test_bug1801_pre_welcome_and_diag_nan`).
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: `make test` (all 10 parts, ASan+UBSan+TSan+fuzz) and SPORE-lab `smoke` (`20261211-013529`, 14/14), 0 faults.

## History
- 2026-12-11: opened from Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (`4fa2cad9`).
- 2026-12-11: fixed (2810c387) and verified via full `make test` (10/10) and live SPORE-lab verification (37/37 passed, 0 faults).
