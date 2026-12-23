---
id: BUG-2066
title: core: savestrip LiveRef UAF/ABA, EventLog/PlantProbe/app_update SEH guards, and UTF-16 low-surrogate underflows
status: fixed
kind: crash
stage: All
reported: 2026-12-22
source: internal-audit-0.8.10
role: both
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: eb6ab957 49cc73c0 86b1dbd9
tests: make test
signature:
docs:
related:
---

## Report
savestrip avatar_herd_save_end kept raw pointers without serial checks and h_EventLogWrite overwrote EventLog ResourceKeys without SEH recovery; gamefixes PlantProbeGuard used raw RAII instead of CALL_GUARD_DEPTH and app_update_guard could stick g_in_sim_update/readable cache on SEH unwind; UTF-16 decoders in creature_rivals.cpp, space_map.cpp, and creations_library.cpp underflowed on invalid low surrogates.

## Root cause
Code inspection confirmed raw void* reuse risk after SEH in savestrip.cpp, unregistered SEH unwind paths in gamefixes.cpp, and missing 0xDC00..0xDFFF validation on c[1] in UTF-16 decoders.

## Fix
Migrated g_ah_herd/g_ah_removed_vec to game::LiveRef and wrapped h_EventLogWrite with game::swap_open SEH recovery; registered PlantProbeGuard via CALL_GUARD_DEPTH and added stack-SP SEH recovery for app_update_guard (g_in_sim_update + readable cache); validated UTF-16 surrogate pairs in creature_rivals.cpp, space_map.cpp, and creations_library.cpp.

## Verification
PASS: make test (readable_cache_tests, ratchet_lint 0 problems, ASan/UBSan).
no-fail-run: SEH/UAF/UTF-16 hardening verified via build and host suite.

## History
- 2026-12-22: opened and fixed in the pre-0.8.10 full codebase audit pass.
- 2026-12-22: released in 0.8.10.
