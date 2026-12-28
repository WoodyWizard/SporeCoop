---
id: BUG-2131
title: Build: installer can stay stale after an included updater header changes
status: open
kind: tooling
stage: Tools
reported: 2026-12-27
source: Local follow-up review and isolated regression checks
role: both
versions: 0.8.14 (main at 99cfca9b)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1993
---

## Report
After a header edit both test binaries rebuild correctly but the installer can stay up to date with older code. The clean build is unaffected.

## Root cause
The installer rule in Makefile:100 depends on a manual subset of headers. installer/install.h includes updater/winupdate.h, which is missing from the installer prerequisites. The new per-source win_tests objects correctly track it.

## Fix
Open. Give the installer its own object and dependency files and preserve its version flags. Check that test-win rebuilds the intended installer after an indirect header change.

## Verification
In a disposable 99cfca9b archive build the installer and both test targets. Plant compile errors in host_world.h and winupdate.h. Both test targets fail on the planted errors while make build/SporeCoopSetup.exe says it is up to date. Touching installer/install.cpp exposes the Windows header error during installer compilation.

## History
- 2026-12-27: Opened during follow-up review of main at 99cfca9b. No live gameplay verification or fix yet.
