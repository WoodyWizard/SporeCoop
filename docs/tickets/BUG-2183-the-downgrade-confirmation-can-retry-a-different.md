---
id: BUG-2183
title: The downgrade confirmation can retry a different release after the setup list refreshes
status: fixed
kind: bug
stage: Tools
reported: 2026-12-29
source: Local module review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l3-setup
commits: 5d5ae022
tests: tests/win_tests.cpp, tests/release_tsan.cpp
switch: none (installer downgrade confirmation binding verified with pre-fix FAIL and post-fix PASS unit tests)
signature:
docs:
related: BUG-0094, BUG-1545, BUG-2067
---

## Report
The downgrade prompt can name 0.8.13 while its Yes action applies 0.8.14. Start with 0.8.15 installed and 0.8.13
available locally. Click Install before the background lookup finishes. Deliver a stable 0.8.14 list update
while the first job is finishing, then confirm the 0.8.13 prompt. Both candidates are older than the installed
version.

## Root cause
installer/setup.cpp:428-429 disables controls during a job, but WM_INFO at 693-695 still rebuilds the automatic
selection at 322-333. WM_DONE at 713-727 prompts using j->older, deletes the original job and calls start_job
again with downgrade enabled. Lines 519-529 rebuild the target from the current UI. The retry can therefore
authorize a different downgrade than the one presented.

## Fix
Bound downgrade confirmation and retry to the original job's immutable target across `installer/setup_logic.h`,
`installer/install.h`, `installer/install.cpp`, and `installer/setup.cpp`:
- Added `inst::ResolvedTarget` output from `do_install` capturing the exact target version, observed installed
  version, and local pack path or remote `upd::Release` that triggered `Result::Older`.
- Added `inst::DowngradeConfirmation` and `inst::prepare_downgrade_retry` in `installer/setup_logic.h` to
  revalidate the game root and installed version after user confirmation: returns `Proceed` with immutable
  pinned target options (`pack` or `pinned_release`, `expected_version`, `expected_installed`), `Reconfirm` when
  the installed version changed to another newer version, or `Cancel` when the root changed or the installed
  version is no longer newer.
- Added `expected_version`, `expected_installed`, and `pinned_release` enforcement inside `do_install` so on-disk
  pack replacement or concurrent installed-version drift before apply is rejected or re-prompted safely.
- Updated `setup.cpp` `WM_DONE` to launch confirmed retries directly via `launch_job` with the validated pinned
  options instead of reading the current UI controls.

## Verification
- Pre-fix FAIL (`d7cc4b05`): with `0.8.15` installed, local `0.8.13`, and a `0.8.14` `WM_INFO` refresh before
  retry, confirming the `0.8.13` prompt applied `0.8.14`; control without `WM_INFO` applied `0.8.13`.
- Post-fix PASS (`5d5ae022`):
  - `make test-tsan` (`tests/release_tsan.cpp`): `BUG-2183 downgrade binding: ok` covering local and remote
    pinned retries after a `0.8.14` picker refresh, root change cancellation, installed upgrade reconfirmation
    (`0.8.16`), and older/uninstalled cancellation.
  - Portable host harness compiling production `do_install` + `setup_logic.h`: both `refresh=0` and `refresh=1`
    applied `0.8.13` after confirming `0.8.13` despite picker refresh to `0.8.14`.
  - `make -j setup coop test-win`: cross-built `SporeCoopSetup.exe` and `win_tests.exe`
    (`test_downgrade_confirmation_binding` in `tests/win_tests.cpp`, covering local and remote pinned retries,
    on-disk pack swap rejection, installed-version drift reconfirmation/failure, and root change cancellation)
    with zero warnings. Live Wine `win_unit` execution is pending integrator lane run.

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
- 2026-12-30: Fixed in `5d5ae022` on `fix/l3-setup` with unit and TSan regression coverage.
- 2026-12-30: released in 0.8.16.
