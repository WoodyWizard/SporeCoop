---
id: BUG-2138
title: Release documentation still identifies 0.8.14 as current after 0.8.15
status: open
kind: tooling
stage: Tools
reported: 2026-12-29
source: Local follow-up review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-0165
---

## Report
The installation guidance points players to v0.8.14 as the latest version even on the 0.8.15 release tree.

## Root cause
The version in mods/coop/coop.cpp and the latest CHANGELOG.md release section changed to 0.8.15. The README's
update instruction and current release line retained 0.8.14. Historical highlights use the same number for a
legitimate reason.

## Fix
Open. Align the current release and update instructions with the shipped version. Compare the current-release
marker with the mod version in the release checks, leaving historical paragraphs alone.

## Verification
At c4c41e0d compare README.md lines 413 and 475 with COOP_VERSION at mods/coop/coop.cpp:4, CHANGELOG.md:5 and
the local tag v0.8.15. The two current-version statements give 0.8.14 while the other three values agree on
0.8.15.

## History
- 2026-12-29: Opened during the follow-up review of main at c4c41e0d.
