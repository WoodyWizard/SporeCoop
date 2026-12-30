---
id: BUG-2184
title: An unavailable latest redirect lets setup promote a preview from the fallback feed
status: open
kind: bug
stage: Tools
reported: 2026-12-29
source: Local module review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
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
Open. Preserve explicit preview choices, but separate an unverified list from a verified default. If the
redirect fails, avoid selecting a known preview by default and handle missing stable information explicitly.

## Verification
Compiled list_releases, the real Atom parser and default_release with deterministic HTTP stand-ins. With API
unavailable, feed entries 0.9.0-rc1 then 0.8.15 and a successful latest redirect, setup picked 0.8.15. Failing
only the redirect returned a successful list with the preview unmarked and selected 0.9.0-rc1. No requests were
sent.

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
