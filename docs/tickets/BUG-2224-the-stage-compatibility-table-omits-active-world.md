---
id: BUG-2224
title: The stage compatibility table omits active world state and voting messages
status: fixed
kind: bug
stage: All
reported: 2026-12-29
source: Local architecture review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l3-wire
commits: 02a8454b
tests: tests/validate_tests.cpp, tests/net_tests.cpp, tools/msg_manifest.py
switch: net.family_check
signature:
docs: docs/04-netcode.md
related: BUG-1137, BUG-1249, BUG-1546, BUG-1550
---

## Report
A declared major revision mismatch can pass the stage-specific join decision despite active messages from that
family. This is a compatibility policy gap for mismatched builds. The test changes one revision in memory, and
does not claim that two published builds already disagree.

## Root cause
mods/coop/net/messages.def:100-105,169,186,205 assigns WSTATE and RIVALS_FACTION to npc and VOTE to creature.
The npc stage mask omits Cell and Space. Creature omits Cell. wsync.cpp:1983-1999,2119 emits Cell spending and
Space design rows. space_rivals.cpp:1069-1071 uses faction updates. vote.cpp:1581-1588,1929-1943 starts the Cell
transition vote and emits VOTE. The reply READY is session-wide. net/compat.h:73-77,93-103 ignores mismatches
outside the mask in the join check at net/session.cpp:906,929-937. tests/validate_tests.cpp:1813-1819 even
expects the Creature conflict to be ignored in Cell.

## Fix
Added explicit cross-stage consumer declarations via `STAGE_USE` in `mods/coop/net/messages.def`, composed into
`kFamilies[].stages` at compile time in `mods/coop/net/manifest.h` and exposed through `family_stages()` /
`used()` in `mods/coop/net/compat.h` (gated by `coop.fix net.family_check`):
- `npc` extends with `STAGE_CELL | STAGE_SPACE` (effective mask: all 5 gameplay stages, exempting menus),
  covering `MSG_WSTATE` Cell spending rows (`cell_spent`, `cell_spend_ack`, `cell_spent_own`), Space `WSTATE`
  rows (`stages`, `tod`, `civ_design`), `MSG_RIVALS_FACTION` in Cell and Space, and Space `MSG_WOBJ`.
- `creature` extends with `STAGE_CELL | STAGE_TRIBE | STAGE_CIV | STAGE_SPACE` (effective mask: all 5 gameplay
  stages, exempting menus), covering `MSG_VOTE` across gameplay stages (Cell transition/editor, Tribe
  outfitter/graduation, Civ superweapon/launch/design, Space design), Cell `MSG_PROGRESS`, cross-stage
  `MSG_EFFECT`, and `MSG_WORLD_TIME`.
Unrelated stage families (`cell`, `tribe`, `civ`, `space`, `shared`), menu joins (only `STAGE_ALWAYS`), minor
version interoperability, and session-wide `READY` remain unchanged, and wire bytes/family revisions do not
change. Updated `tools/msg_manifest.py` to parse and validate `STAGE_USE`, regenerated `docs/04-netcode.md`,
revised `test_compat` in `tests/validate_tests.cpp`, and added end-to-end join tests in
`tests/net_tests.cpp` (`test_bug2224_cross_stage_family_compat`).

## Verification
- Pre-fix FAIL (`d7cc4b05`, `stage_matrix.py` probe): `Cell WSTATE family=4 stage_conflict=0`, `Space WSTATE
  family=4 stage_conflict=0`, `Space RIVALS_FACTION family=4 stage_conflict=0`, `Cell VOTE family=3
  stage_conflict=0` (while `Civ WSTATE`, `Creature VOTE`, `Cell READY`, and `all_conflict` were 1).
- Post-fix PASS (`02a8454b`): all active paths (`Cell WSTATE`, `Space WSTATE`, `Civ WSTATE`, `Space
  RIVALS_FACTION`, `Cell VOTE`, `Creature VOTE`, `Cell READY`) report `stage_conflict=1`, while controls
  (`Menu WSTATE`, `Menu VOTE`, `Cell TRIBE_STATE`, `Cell SPACE`, `Cell CIV_STATE`, `Space CELL_STATE`) remain
  `stage_conflict=0`. `make unit-net` passes all 8 shards plus `fakepeer_check` (and `--nofix` fails all 3
  active cross-stage mismatch cases in `test_bug2224_cross_stage_family_compat` with `net.family_check` off).
  ASan+UBSan+LSan `validate_tests`, `wire_tests`, `wire_golden_tests`, `cell_tests`, `civ_tests`, `make -j$(nproc)
  coop`, `msg_manifest.py check`, `msg_manifest.py --self-test`, `labimpact.py --check`, `ratchet_lint.py`,
  `refactor_oracle.py --verify`, and `docs_lint.py` all pass.

## History
- 2026-12-29: Opened during the architecture review of main at c4c41e0d.
- 2026-12-30: Fixed in 02a8454b on fix/l3-wire; verified with stage-matrix check, `validate_tests`, and `net_tests`.
- 2026-12-30: released in 0.8.16.
