---
id: BUG-2179
title: Setup ignores the requested offline version when a newer local pack is present
status: fixed
kind: bug
stage: Tools
reported: 2026-12-29
source: Local module review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l3-setup
commits: adec41a5
tests: tests/win_tests.cpp, tests/release_tsan.cpp
switch: none (installer offline pack matching verified with pre-fix FAIL and post-fix PASS unit tests)
signature:
docs:
related: BUG-0094, BUG-1545, BUG-1766
---

## Report
Run an offline setup with /S /version:0.8.13 on a clean target. One matching pack beside the setup works. Adding
SporeCoop-0.8.15.pack makes the same request look for 0.8.13 online and fail even though the requested file is
still available. This prevents an offline player from matching a partner's build.

## Root cause
installer/install.cpp:251-266 picks a single highest version through updater/pack.cpp:280-294 before do_install
considers opt.version at installer/install.cpp:307-326. A miss against that one pack immediately enters release
resolution. An explicit /pack path has its own path at 300-305.

## Fix
Updated `updater/pack.h`, `updater/pack.cpp`, `installer/install.h`, and `installer/install.cpp` to resolve
explicit `/version` requests across all local `SporeCoop-*.pack` candidates before querying online releases:
- Added deterministic `upd::version_matches`, `upd::match_pack_names`, and `upd::sort_pack_names_desc`.
- `inst::local_pack` and `inst::do_install` enumerate all `SporeCoop-*.pack` candidates in `pack_dir`, match
  against `opt.version` regardless of filesystem enumeration order or newer packs present, and verify both
  `read_pack_version` header and full `read_pack_file` parsed version before accepting a local candidate.
- Added `inst::local_pack_versions` to expose all header-verified local packs sorted newest-first.
- Preserved explicit `/pack` priority, newest-by-default behavior when `/version` is omitted, and existing
  downgrade checks; mismatched or corrupt headers are rejected and cannot silently substitute another version.

## Verification
- Pre-fix FAIL (`d7cc4b05`): with `SporeCoop-0.8.13.pack` and `SporeCoop-0.8.15.pack` present in either
  enumeration order, offline `/version:0.8.13` performed 1 online lookup and installed nothing; control with only
  `SporeCoop-0.8.13.pack` installed `0.8.13` with 0 lookups.
- Post-fix PASS (`adec41a5`):
  - `make test-tsan` (`tests/release_tsan.cpp`): `BUG-2179 pack matching: ok` covering forward/reverse enumeration
    orders, exact-vs-canonical ordering, prerelease separation, and descending pack sort.
  - Portable host harness compiling production `local_pack` and `do_install`: both two-file enumeration orders
    installed `0.8.13` with `lookup=0`, while mismatched and corrupt `0.8.13` headers failed cleanly without
    substituting `0.8.15`.
  - `make -j setup coop test-win`: cross-built `SporeCoopSetup.exe` and `win_tests.exe`
    (`test_offline_version_pack_selection` in `tests/win_tests.cpp`, covering both orders, newest-by-default
    control, downgrade checks, explicit `/pack` priority, mismatched/corrupt/missing packs, and `/S /version:0.8.13`
    CLI execution) with zero warnings. Live Wine `win_unit` execution is pending integrator lane run.

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
- 2026-12-30: Fixed in `adec41a5` on `fix/l3-setup` with unit and TSan regression coverage.
- 2026-12-30: released in 0.8.16.
