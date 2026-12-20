---
id: BUG-1886
title: Symbols & Tooling: symbol trap notes, DWARF line-0 triage_symbols_check, lab_selftest mem_script timing, and duplicate suite name lint
status: fixed
kind: bug
stage: Tools
reported: 2026-12-18
source: PR and fork forensic audit (v0.8.8.7)
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch:
commits: 9258f041
tests: make test, triage_symbols_check, lab_selftest, tools_selftest
signature:
docs:
related:
---

## Report
Four tooling and symbol-documentation pitfalls remained in v0.8.8.7:
1. `data/symbols/overrides_dc04aee5.sym` lacked clarifying trap notes for `Creature_SetHerd` and `SimCamera_LookAt` calling/semantic traps.
2. `tools/tests/triage_symbols_check.py` (`planted_offset()`) could pick a DWARF line-0 instruction address on newer LLVM/MinGW builds and fail deterministically.
3. `tools/tests/lab_selftest.py` (`mem_script`) had a tight timing window under load.
4. `tools/tests/test_lint.py` did not flag duplicate test names registered in `tools/tests/suite.py`.

## Root cause
Missing DWARF line-0 filtering in `triage_symbols_check.py`, tight RSS check timing in `lab_selftest.py`, and missing duplicate-name check in `test_lint.py`.

## Fix
- `data/symbols/overrides_dc04aee5.sym`: clarified `Creature_SetHerd` and `SimCamera_LookAt` trap notes alongside newly verified hooks (`MatchesBehaviorTarget`, `ExplosionDelayExpiry`, `Empire_AttitudeCheck`, `Totem_AddSegment`).
- `tools/tests/triage_symbols_check.py`: hardened `planted_offset()` to skip DWARF line-0 entries.
- `tools/tests/lab_selftest.py`: hardened `mem_script` timing.
- `tools/tests/test_lint.py` & `tools/tests/tools_selftest.py`: added duplicate `suite.py` test-name lint and self-test coverage.

## Verification
- no-fail-run: verified directly via `triage_symbols_check.py` (`0 failure(s)`), `lab_selftest.py`, `test_lint.py`, and `tools_selftest.py` inside `make test`.
- PASS `make all test-win`, `make test`, and `binary_truth_check.py`.

## History
- 2026-12-18: identified during full PR and fork forensic audit against v0.8.8.7, fixed in `9258f041`, and verified with `make test`.
- 2026-12-19: released in 0.8.9.
