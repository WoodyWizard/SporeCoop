---
id: BUG-2065
title: core: defer direct UI/3D/DBPF/economy/disk mutations out of Present() (SK_EV_FRAME) across core and stage modules
status: fixed
kind: bug
stage: All
reported: 2026-12-22
source: internal-audit-0.8.10
role: both
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: eb6ab957 062c9bbd 49cc73c0 8c8d3045 86b1dbd9
tests: make test
signature:
docs:
related:
---

## Report
Audit identified direct engine UI/3D/DBPF/economy mutations and synchronous FlushFileBuffers/MoveFileExW disk syncs executing inside Present() (SK_EV_FRAME) across shared.cpp, parts.cpp, dna.cpp, session_glue.cpp, creations.cpp, creations_library.cpp, creations_captain.cpp, designs.cpp, wsync.cpp, spacecoop.cpp, space_eco.cpp, space_map.cpp, space_rivalry.cpp, space_rivals.cpp, tribe_rivals.cpp, and creature_rivals.cpp.

## Root cause
Violates CLAUDE.md Rule 2 (engine UI, DBPF, property lists, and blocking I/O must run outside Present via SkHost::run_outside_frame).

## Fix
Deferred all identified in-Present engine mutations and synchronous library disk writes via coalesced/FIFO H->run_outside_frame tasks with epoch/session/LiveRef invalidation guards.

## Verification
PASS: make test (full host suite + ratchet_lint 0 problems) and clean Windows build.
no-fail-run: architectural contract hardening across 16 modules.

## History
- 2026-12-22: opened and fixed in the pre-0.8.10 full codebase audit pass.
- 2026-12-22: released in 0.8.10.
