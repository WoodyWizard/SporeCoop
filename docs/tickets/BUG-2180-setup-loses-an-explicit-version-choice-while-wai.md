---
id: BUG-2180
title: Setup loses an explicit version choice while waiting for the release list
status: fixed
kind: bug
stage: Tools
reported: 2026-12-29
source: Local module review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l3-setup
commits: 49e3d2e0
tests: tests/win_tests.cpp, tests/release_tsan.cpp
switch: none (GUI version picker state logic verified with pre-fix FAIL and post-fix PASS unit tests)
signature:
docs:
related: BUG-1545, BUG-1766, BUG-2179
---

## Report
Start the graphical setup with /version:0.8.15 and a 0.8.13 pack beside it. Even when the release list later
includes 0.8.15, the job starts with 0.8.13 unless the user reselects the requested version. The same timing
occurs on a setup restart that forwards the selected version.

## Root cause
installer/setup.cpp:606-607 seeds the selection. At 634-637 the first rebuild runs before the list request.
Lines 322-333 fall back to the local entry and overwrite g_selected_ver while g_user_selected_ver stays true.
The next rebuild at 694 now preserves the fallback. Lines 521-529 overwrite the requested job version. This
precedes any lookup by do_install.

## Fix
Extracted the portable setup version-picker state machine into `installer/setup_logic.h` and wired
`installer/setup.cpp` to use it:
- `VersionPickerState` keeps `explicit_version` / `has_explicit` independent of provisional dropdown entries;
  `rebuild_version_picker` never overwrites an explicit `/version:` or user selection with a local fallback pack.
- While the async release list is pending (`!ri.done`), an explicit non-local version remains active as a
  `(checking GitHub...)` entry so submitting before or after list completion targets the requested version and
  elevation restart forwards it intact.
- When the release list finishes (`ri.done`) without the requested version, the picker displays it as unavailable,
  sets `needs_explicit_choice = true`, disables Install, and refuses `build_gui_install_options` until the user
  explicitly selects an available version in the dropdown.

## Verification
- Pre-fix FAIL (`d7cc4b05`): with `/version:0.8.15` and local `0.8.13` beside Setup, initial rebuild overwrote
  selection to `0.8.13` and final job targeted `0.8.13` even after `0.8.15` arrived; control without the local
  file preserved `0.8.15`.
- Post-fix PASS (`49e3d2e0`):
  - `make test-tsan` (`tests/release_tsan.cpp`): `BUG-2180 picker state: ok` verifying `/version:0.8.15` with and
    without local `0.8.13` both before and after list completion, elevation forwarding, unavailable requested
    version blocking provisional `0.8.13` until explicit user pick, and BUG-2184 unverified-feed prompt control.
  - Portable host harness compiling production `setup_logic.h` + `local_pack_versions`: both `local=0` and
    `local=1` kept `0.8.15` before and after `WM_INFO`.
  - `make -j setup coop test-win`: cross-built `SporeCoopSetup.exe` and `win_tests.exe`
    (`test_setup_explicit_version_gui` in `tests/win_tests.cpp`, launching real GUI `SporeCoopSetup.exe` with
    `/version:0.8.15` and `/version:0.8.99` beside local `0.8.13`) with zero warnings. Live Wine `win_unit`
    execution is pending integrator lane run.

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
- 2026-12-30: Fixed in `49e3d2e0` on `fix/l3-setup` with unit and TSan regression coverage.
- 2026-12-30: released in 0.8.16.
