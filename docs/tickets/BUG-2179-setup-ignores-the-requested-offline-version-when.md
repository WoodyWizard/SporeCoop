---
id: BUG-2179
title: Setup ignores the requested offline version when a newer local pack is present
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
Open. When /version is explicit, resolve that version among local candidates and check its header before trying
online releases. Preserve explicit /pack priority, newest-by-default behavior and the existing downgrade check.

## Verification
The actual local_pack, pick_pack, find_release and do_install ran with an in-memory directory, filename-matched
pack headers, offline responses and a recording apply function. One file produced 0.8.13 with zero release list
requests. With two files both enumeration orders produced one lookup and no apply. No installer or network was
used.

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
