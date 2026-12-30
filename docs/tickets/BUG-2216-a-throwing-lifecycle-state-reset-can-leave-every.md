---
id: BUG-2216
title: A throwing lifecycle state reset can leave every later transition queued forever
status: fixed
kind: bug
stage: All
reported: 2026-12-29
source: Local lifecycle architecture review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l3-life
commits: dc8470c5
tests: tests/core_tests.cpp
switch: none (dispatcher exception safety and fault accounting; verified by native pre-fix FAIL vs post-fix PASS tests)
signature:
docs:
related: BUG-1141, BUG-1998
---

## Report
If a state owner throws during reset or residual accounting and an outer caller catches that exception, the
dispatcher remains busy. Later session teardown is accepted into a queue that no longer drains. This is a
fault-injection result. The probe does not estimate how often a production owner could throw.

## Root cause
mods/coop/lifecycle.h:245-259 catches observer failures. The state callbacks at 80-86 and held at 65-75 run
outside call_hook from run_event at 309 or 320. fire at 324-340 sets running before dispatch and clears it
only on normal return. pump_game at 361 refuses to run while running is true. The callback signatures do not
enforce noexcept.

## Fix
Added `lifecycle::RunGuard` in `mods/coop/lifecycle.h` so `fanout().running` is restored on every exit from
`fire()` and `pump_game()`, switched `Fanout::pending` to `std::deque` with pop-before-dispatch so an
aborted event cannot replay already-dispatched entries, and wrapped state-owner `reset()`, `held()`, and
`digest()` calls (`call_reset()`, `call_held()`, `digest_of()`) in `try/catch (...)` with `Entry::faults`,
`fanout().faults`, and `fanout().last_fault` (`<owner>:reset`, `<owner>:held`, `<owner>:digest`) accounting.
Failed state resets still continue through remaining owners and record a non-zero residual sentinel
(`<owner> 1`) whenever `held()` returns 0 or throws (and `0xFFFFFFFF` on throwing `digest()`), so a failed
teardown or broken accounting callback can never silently report clean.

## Verification
- Pre-fix FAIL (`d7cc4b05`, `tests/core_tests.cpp` under ASan+UBSan): the throwing-hook control (`inj=1`)
  passed, while throwing in state `reset()` (`inj=2`), state `held()` (`inj=3`), and direct
  `held()`/`residual()`/`fingerprint()` calls failed 32 checks (`threw=1`, `running=1`, `pending` stranded,
  `faults=0`, subsequent world owner un-reset on `inj=2`, later `kSessionEnd` hook never called, and empty
  residual accounting).
- Post-fix PASS (`dc8470c5` and `9f193d1e`): `tests/core_tests.cpp` (ASan+UBSan and TSan), `tests/npc_tests.cpp`
  (ASan+UBSan), `tests/infra_crypto_equivalence_tests.cpp` (ASan+UBSan), `make -j$(nproc) coop` (zero warnings),
  and `tools/ratchet_lint.py` all pass. Throwing in hook, `reset()`, `held()`, or `digest()` records per-owner
  and dispatcher faults, preserves non-clean residual/fingerprint reporting, resets remaining owners, drains
  pending nested events, restores `running=false` (including via `RunGuard`), and allows subsequent
  `kSessionEnd` teardown to execute once.

## History
- 2026-12-29: Opened during architecture review of main at c4c41e0d.
- 2026-12-30: Fixed in dc8470c5 on fix/l3-life; verified with ASan+UBSan, TSan, Windows cross-build, and ratchet_lint.
- 2026-12-30: released in 0.8.16.
