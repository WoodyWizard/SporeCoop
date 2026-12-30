---
id: BUG-2180
title: Setup loses an explicit version choice while waiting for the release list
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
Open. Keep the requested version independent of the provisional selection until list resolution. When the
request cannot be satisfied, show it as unavailable and require an explicit choice before submitting a different
version.

## Verification
Compiled the production rebuild_versions and job option selection with a simulated combo box and real
ReleaseBox. With the 0.8.13 local file the initial choice and final job were both 0.8.13. With only the local
file removed the same two refreshes preserved 0.8.15. Simulated UI events only.

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
