---
id: BUG-2138
title: Release documentation still identifies 0.8.14 as current after 0.8.15
status: fixed
kind: tooling
stage: Tools
reported: 2026-12-29
source: Local follow-up review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l3-setup
commits: 3a1cf839
tests: tools/ci_lint.py
switch: none (release documentation and lint check)
signature:
docs: README.md
related: BUG-0165
---

## Report
The installation guidance points players to v0.8.14 as the latest version even on the 0.8.15 release tree.

## Root cause
The version in mods/coop/coop.cpp and the latest CHANGELOG.md release section changed to 0.8.15. The README's
update instruction and current release line retained 0.8.14. Historical highlights use the same number for a
legitimate reason.

## Fix
Updated active release markers in `README.md` from `0.8.14` to `0.8.15` (`## What's new in 0.8.15` plus anchor
`#whats-new-in-0815` and `0.8.15` highlight bullet, FAQ update instruction `v0.8.15`, `Current release: v0.8.15`,
wire-compatibility range `0.8.6` through `0.8.15`, and example text) while preserving historical `0.8.14`
highlights and the Buy Me a Coffee support links. Added `lint_release_version_markers()` and mutation self-tests
to `tools/ci_lint.py` verifying that `README.md`'s active release markers match `COOP_VERSION` in
`mods/coop/coop.cpp` and the latest release section in `CHANGELOG.md`.

## Verification
- Pre-fix FAIL (`d7cc4b05`): `README.md` named `0.8.14` in `## What's new in 0.8.14`, the FAQ update instruction,
  and `Current release: v0.8.14` while `mods/coop/coop.cpp` and `CHANGELOG.md` agreed on `0.8.15`; running the
  new `tools/ci_lint.py` against the pre-fix `README.md` failed with exit code 1 reporting all 3 stale markers.
- Post-fix PASS (`3a1cf839`): `python3 tools/ci_lint.py` (`0 problem(s)`), `python3 tools/ci_lint.py --self-test`
  (`0 problem(s)`, confirming single-marker mutations fail while historical `0.8.14` text passes),
  `python3 tools/docs_lint.py` (`0 problem(s)`), and `make unit-tools` all passed.

## History
- 2026-12-29: Opened during the follow-up review of main at c4c41e0d.
- 2026-12-30: Fixed in `3a1cf839` on `fix/l3-setup` with automated active-marker verification in `tools/ci_lint.py`.
- 2026-12-30: released in 0.8.16.
