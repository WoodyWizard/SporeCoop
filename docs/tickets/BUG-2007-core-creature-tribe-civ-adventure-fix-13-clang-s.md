---
id: BUG-2007
title: Core, Creature, Tribe, Civ, Adventure: fix 13 Clang Static Analyzer path-sensitive null dereference and pointer-arithmetic UB sites
status: fixed
kind: crash
stage: All
reported: 2026-12-22
source: Wave 1 Clang Static Analyzer sweep
role: host,guest
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: 66426dd9
tests: make test
signature:
docs:
switch: none (null-pointer dereference and UB guards; always on)
related:
---

## Report
Running `i686-w64-mingw32-clang++ --analyze` with the full project flags across 40 core modules reported 14 path-sensitive null-pointer dereferences and null-pointer-arithmetic UB sites across 10 source files (`social.cpp`, `tribe.cpp`/`tribe_internal.h`, `civ.cpp`, `civ_host.cpp`, `civ_rivals.cpp`, `adventure.cpp`, `npc.cpp`, `world.cpp`, `gamefixes.cpp`, and `space_contracts.cpp`), including unchecked `H->log` / `C.sess->players()` after prior null checks, null pointer subtraction (`m1 - m0` in `social.cpp`), null `sg` pointer arithmetic in `space_contracts.cpp`, and unchecked `o_CivRefreshUnlocks` / host pointers.

## Root cause
Functions checked `H`, `C.sess`, `sg`, or range pointers on one branch and unconditionally dereferenced or performed pointer arithmetic on them on subsequent paths.

## Fix
- Added explicit null guards and safe bounds checks across all 10 affected files (`mods/coop/social.cpp`, `mods/coop/tribe.cpp`, `mods/coop/tribe_internal.h`, `mods/coop/civ.cpp`, `mods/coop/civ_host.cpp`, `mods/coop/civ_rivals.cpp`, `mods/coop/adventure.cpp`, `mods/coop/npc.cpp`, `mods/coop/world.cpp`, `mods/coop/gamefixes.cpp`, and `mods/coop/space_contracts.cpp`).
- Re-ran Clang Static Analyzer across all 10 files (and 30 additional heavy modules) and verified warning count dropped from 14 to 0 across all 40 analyzed modules.

## Verification
- FAIL before fix: Clang Static Analyzer reported 14 `core.NullDereference` / `core.CallAndMessage` / `core.NullPointerArithm` warnings across 10 of 40 analyzed files.
- PASS after fix: re-running `i686-w64-mingw32-clang++ --analyze` reported 0 warnings across all 40 analyzed files; `make test` PASS.

## History
- 2026-12-22: filed and fixed from Wave 1 Clang Static Analyzer sweep.
- 2026-12-22: released in 0.8.10.
