---
id: BUG-2000
title: Refactor: pure-move flat splits of monolithic Tribe, NPC, and Space source files
status: fixed
kind: bug
stage: All
reported: 2026-12-20
source: 0.8.9.1 architecture & stability audit (Stage 12)
role: host,guest
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: aaa107e1, 15175d15, 61ffee81
tests: tests/fixes_tests.cpp
signature:
docs:
related: BUG-1138, BUG-1998, BUG-1999
---

## Report
The 0.8.9.1 architecture audit highlighted that the largest monolithic stage files (`tribe.cpp` at 10,190 lines, `npc.cpp` at 7,553 lines, and `spacecoop.cpp` at 6,971 lines) increase merge conflicts, cognitive load, and accidental regressions during concurrent development.

## Root cause
Multiple distinct stage subsystems accumulated inside single `.cpp` files without extracting cohesive domain units into flat sibling files sharing an `_internal.h` header.

## Fix
Pure-move flat splits (zero behavior changes) across three atomic commits, automatically picked up by `Makefile` (`mods/coop/*.cpp`):
- `aaa107e1` (Tribe): split `mods/coop/tribe.cpp` (10,190 -> 6,204 lines, -3,986 lines) into `tribe_epic.cpp` (790 lines), `tribe_abilities.cpp` (1,480 lines), `tribe_buildings.cpp` (733 lines), `tribe_selection.cpp` (321 lines), and `tribe_animals.cpp` (902 lines), sharing `mods/coop/tribe_internal.h`.
- `15175d15` (Creature/NPC): split `mods/coop/npc.cpp` (7,553 -> 6,301 lines, -1,252 lines) into `npc_track.cpp` (301 lines) and `npc_debug.cpp` (907 lines), sharing new `mods/coop/npc_internal.h`, and updated `tools/labimpact.py` (`mods/coop/npc_*`).
- `61ffee81` (Space): split `mods/coop/spacecoop.cpp` (6,971 -> 5,969 lines, -1,002 lines) into `spacecoop_rescue.cpp` (418 lines), `spacecoop_jump.cpp` (322 lines), and `spacecoop_terra.cpp` (367 lines), sharing new `mods/coop/spacecoop_internal.h`.

## Verification
no-fail-run: pure-move refactoring with zero behavioral change, verified by full build, fix-table registration parity, and static lints
- `make -j$(nproc) build/coop.dll` compiled and linked cleanly with zero warnings across all 10 new `.cpp` files and 2 new `_internal.h` headers.
- `fixes_tests`: `1050 registrations, 1019 fix bools defined` (exact parity).
- `labimpact.py --check` (`353 mods/coop C++ files, 0 unclassified`), `ratchet_lint.py` (`0 problem(s)`), `re_lint.py` (`0 problem(s)`), and `static_guard_lint.py` (`353 files, 0 problem(s)`) all passed.

## History
- 2026-12-20: opened.
- 2026-12-21: fixed in aaa107e1, 15175d15, 61ffee81 (Stage 12 of 0.8.9.1 audit).
