---
id: BUG-1993
title: Build: separate host unit build dirs and compiler/flags stamp so SKIP_SANITIZERS=1 binaries are never reused
status: fixed
kind: bug
stage: Tools
reported: 2026-12-20
source: 0.8.9.1 architecture & stability audit (Stage 5)
role: host
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: 79d3f3bf
tests: tools/tests/tools_selftest.py, make test
signature:
docs:
related: BUG-0252, BUG-1120
---

## Report
Running `make test SKIP_SANITIZERS=1` followed by `make test` without `make clean` reused `build/host/<test>` binaries compiled without `-fsanitize=address,undefined`, silently skipping ASan/UBSan checks on `unit-cpp` binaries (`core_tests`, `sim_chaos_tests`, etc.). Additionally, compiler version upgrades did not invalidate cached binaries, `tools/release_dry.sh` did not build `test-win` like `.github/workflows/build.yml`, and CI built `win_tests.exe` without running it on Windows.

## Root cause
All host unit test targets (`UNIT_CPP_BINS`, `net_tests`, `fuzz_decoders`, `release_tsan`) wrote into a single flat `build/host/` directory with no build-configuration or compiler-version dependency.

## Fix
- `Makefile`: separated host build directories into `build/host/regular`, `build/host/asan-ubsan`, and `build/host/tsan`, routed `HOST_UNIT_DIR` by `SKIP_SANITIZERS`, and added a compiler+version+flags stamp (`$(HOST_UNIT_DIR)/.build_cfg`) as a prerequisite of every incremental `UNIT_CPP_BINS` target (while preserving `build/host/crash-*` working directory for `make fuzz`).
- `tools/tests/fakepeer_check.py`: updated default standalone fallback path to `build/host/regular/net_tests`.
- `tools/release_dry.sh`: aligned build step with CI (`make -j"$jobs" LLVM_MINGW="$LLVM_MINGW" all test-win`).
- `.github/workflows/build.yml`: uploaded `win-tests` artifact and added a `test-win` job running `win_tests.exe` natively on `windows-latest` before `release`.
- `tools/tests/tools_selftest.py`: added `build_cfg` check verifying `SKIP_SANITIZERS=1` -> normal switching without `make clean`, `nm` checks confirming absence/presence of `__asan_init`, incremental no-op (`make -q`), and compiler-version change staleness.

## Verification
- no-fail-run: build-system configuration reuse verified and locked by automated `tools_selftest.py build_cfg` check (passes both regular and ASan+UBSan symbol inspection).
- PASS `python3 tools/tests/tools_selftest.py build_cfg`, `python3 tools/ci_lint.py`, `make -j$(nproc) unit-cpp`, `make unit-net unit-fuzz`.

## History
- 2026-12-20: opened from 0.8.9.1 stability audit (Stage 5), fixed in `79d3f3bf`, verified with `tools_selftest.py build_cfg` and host unit suites.
- 2026-12-22: released in 0.8.10.
