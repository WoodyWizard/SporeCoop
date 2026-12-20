---
id: BUG-1878
title: Netcode & SporeKit: handshake family validation, stage_compat UAF, input/PE/console guards, and debug safety
status: fixed
kind: bug
stage: All
reported: 2026-12-18
source: PR and fork forensic audit (v0.8.8.7)
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch:
commits: 9258f041
tests: make test, binary_truth_check, menu_diag
signature:
docs:
related: BUG-0861
---

## Report
Six low-level stability and validation defects remained across `mods/coop/net/`, `sporekit/`, and `mods/coop/debug.cpp`:
1. `read_families()` in `mods/coop/net/protocol.h` accepted `family == 0`, `rev == 0`, and duplicate family IDs on the wire.
2. `Session::stage_compat()` in `mods/coop/net/session.cpp` did not snapshot `gen_` across `cb.compat(...)`, risking UAF if the callback re-entered `host()`/`join()`/`leave()`.
3. `sporekit/input.cpp` did not check `hook_create(...) == 0` or null-check `o_GetAsyncKeyState`/`o_GetKeyState` before dereferencing trampolines.
4. `sporekit/symbols.cpp` (`file_image_base()`) did not seek to `e_lfanew` via `_fseeki64` or use dynamic `module_file_path()`.
5. `sporekit/console.cpp` (`pump_outside_tasks()`) could starve frames when outside tasks re-queued tasks indefinitely.
6. `mods/coop/debug.cpp` allowed `coop.dna add/gain` outside Creature Stage (crashing in Cell Stage) and did not check the `GetCameraToPoint` return value in `c_w2s`.

## Root cause
Each helper omitted defensive validation or generation/budget guards under hostile wire payloads, re-entrant callbacks, non-standard PE headers, or console invocations outside expected stages.

## Fix
- `mods/coop/net/protocol.h` + `mods/coop/net/messages.lock`: rejected `family == 0`, `rev == 0`, and duplicate family IDs in `read_families()`; updated `tests/validate_tests.cpp` and `tests/fuzz_decoders.cpp`.
- `mods/coop/net/session.cpp`: snapshotted `gen_` across `cb.compat(...)` in `Session::stage_compat()`.
- `sporekit/input.cpp`: checked `hook_create(...) == 0` and guarded `o_GetAsyncKeyState`/`o_GetKeyState` against null trampolines.
- `sporekit/symbols.cpp`: fixed `file_image_base()` to seek to `e_lfanew` via `_fseeki64` with dynamic `module_file_path()`.
- `sporekit/console.cpp`: snapshotted entry count for FIFO drain and added an 8 ms QPC/`GetTickCount64` budget in `pump_outside_tasks()`.
- `mods/coop/debug.cpp`: guarded `coop.dna add/gain` on `game::in_creature_stage()` and checked `GetCameraToPoint` return in `c_w2s`.

## Verification
- no-fail-run: verified `read_families()` rejection of zero/duplicate family IDs via dedicated unit test in `tests/validate_tests.cpp` and full ASan/fuzzer runs (`unit-fuzz`, `unit-validate`, `net_tests_asan` 8 shards).
- PASS `make all test-win`, `make test`, `binary_truth_check.py`, and `SPORE-lab` `menu_diag` (`out/lab/20261218-213100`).

## History
- 2026-12-18: identified during full PR and fork forensic audit against v0.8.8.7, fixed in `9258f041`, and verified with unit/fuzz/ASan tests and live `SPORE-lab` runs.
- 2026-12-19: released in 0.8.9.
