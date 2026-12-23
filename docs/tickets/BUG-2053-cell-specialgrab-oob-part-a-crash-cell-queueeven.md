---
id: BUG-2053
title: cell: SpecialGrab OOB part_a crash, Cell_QueueEvent hurt VFX/audio, h_Pair SEH, and Cell Rivals validation
status: fixed
kind: crash
stage: Cell
reported: 2026-12-22
source: internal-audit-0.8.10
role: both
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: 416a010f 325211c3
tests: make test
signature:
docs:
related:
---

## Report
MSG_CELL_MATE SpecialGrab passed untrusted part_a >= 64 into 0x00E68000 (64-slot table OOB AV crash) with no distance checks; BUG-2035 called KillIfDead (0x00E7A770) instead of Cell_QueueEvent(2) (0x00E51EC0) without singleton null checks; cellsync_combat h_Pair/h_Zap mutated kInvuln/kHp without SEH swap protection; Cell Rivals SK_PROGRESS/SK_PVP_HIT/kSubPvpKill lacked rate/range/death verification.

## Root cause
Disassembly of 0x00E68000 / 0x00E83EEE confirmed fixed 64-slot part entry table; DamageCell tail 0x00E7A930..0x00E7A9F5 confirmed 0x00E7A770 is lethal KillIfDead while non-lethal hurt schedules Cell_QueueEvent(2) at 0x00E51EC0 before 0x00E59010.

## Fix
Enforced part_a < 64 || part_a == 0xFFFFFFFF and contact distance in cellsync_mate.cpp; added SporeCoop::Cell_QueueEvent and cell_singletons_ready() checks in cellsync.cpp/cell_rivals.cpp/cellsync_combat.cpp; wrapped h_Pair/h_Zap mutations with game::swap_open; hardened cell_rivals.cpp SK_PROGRESS token-bucket caps, SK_PVP_HIT mode/liveness/range checks, and kSubPvpKill verification.

## Verification
PASS: make test (cell_tests, cell_rivals_tests, ASan/UBSan).
no-fail-run: audit crash/exploit hardening verified via disassembly and host unit tests.

## History
- 2026-12-22: opened and fixed in the pre-0.8.10 full codebase audit pass.
- 2026-12-22: released in 0.8.10.
