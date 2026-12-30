---
id: BUG-2184
title: An unavailable latest redirect lets setup promote a preview from the fallback feed
status: fixed
kind: bug
stage: Tools
reported: 2026-12-29
source: Local module review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l3-setup
commits: 12e5691a
tests: tests/win_tests.cpp, tests/release_tsan.cpp
switch: none (installer/updater release discovery verified with pre-fix FAIL and post-fix PASS unit tests)
signature:
docs:
related: BUG-1545, BUG-1764
---

## Report
If the API list is unavailable and the Atom feed is readable but the latest redirect fails, the version picker
can offer a release candidate as the default despite a stable release in the very same feed. No manual
prerelease choice is required.

## Root cause
updater/winupdate.cpp:387-408 sets prerelease flags only inside the successful redirect branch and returns
success even if that request failed. The entries from updater/pack.cpp:1092-1101 initially have no flags.
installer/install.cpp:16-22 takes the first unflagged entry. installer/setup.cpp:448-453 and 287-291 treat that
entry as latest. BUG-1764 covers a successful redirect.

## Fix
Separated Atom feed listing from verified stable default resolution in `updater/pack.h`, `updater/pack.cpp`,
`updater/winupdate.cpp`, `installer/install.h`, `installer/install.cpp`, and `installer/setup.cpp`:
- Added `Release::unverified_stable`, `upd::is_prerelease_version`, `upd::reconcile_atom_releases`, and
  `upd::default_stable_release`. `parse_releases_atom` marks entries as `unverified_stable = true` and tags
  SemVer prerelease suffixes (`-rc`, `-beta`, `-alpha`, `-pre`, etc.) as `prerelease = true`.
- `list_releases` reconciles Atom entries against `/releases/latest` when the redirect succeeds (clearing
  `unverified_stable` and marking newer/prerelease tags), and keeps entries `unverified_stable` with an explicit
  error when the redirect fails. `latest_release` also rejects `prerelease == true` API responses.
- `default_release` returns `nullptr` when no verified non-prerelease exists instead of falling back to `list[0]`.
- `do_install` only marks `ReleaseInfo::ok` when `default_release` succeeds while keeping `releases` available
  for explicit `/version:` preview installs. Setup GUI displays an explicit prompt requiring a deliberate choice
  instead of auto-selecting an unverified feed head or preview.

## Verification
- Pre-fix FAIL (`d7cc4b05`): with API unavailable, Atom feed `[0.9.0-rc1, 0.8.15]`, and `/releases/latest`
  redirect failing, `list_releases` left `0.9.0-rc1` unmarked (`prerelease=0`) and `default_release` promoted
  `0.9.0-rc1` as default. Control with redirect succeeding selected `0.8.15`.
- Post-fix PASS (`12e5691a`):
  - `make test-tsan` (`tests/release_tsan.cpp`): `BUG-2184 atom/default: ok` covering unverified Atom feed
    (`default_stable_release == nullptr`, `0.9.0-rc1` marked prerelease, explicit `find_release("0.9.0-rc1")`
    preserved), verified redirect control (`0.8.15` default), and prerelease-only API list (`nullptr` default).
  - Portable host harness compiling production `list_releases`, `parse_releases_atom`, `default_release`, and
    `do_install`: `latest_ok=1` selects `0.8.15`, `latest_ok=0` returns `default=none` with `rc_marked=1` and
    `unverified=1` while explicit `/version:0.9.0-rc1` still installs `0.9.0-rc1`.
  - `make -j setup coop test-win`: cross-built `SporeCoopSetup.exe`, `coop.dll`, and `win_tests.exe`
    (`test_atom_unverified_default` in `tests/win_tests.cpp`) with zero warnings. Live Wine `win_unit` execution
    is pending integrator lane run.

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
- 2026-12-30: Fixed in `12e5691a` on `fix/l3-setup` with unit and TSan regression coverage.
- 2026-12-30: released in 0.8.16.
