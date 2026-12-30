---
id: BUG-2183
title: The downgrade confirmation can retry a different release after the setup list refreshes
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
Open. Bind confirmation to the first job's root, exact target and installed version. Reuse the job options and
validate the resolved version again before applying. Ask again if these values change.

## Verification
Executed do_install, the combo rebuild and the actual job option selection in sequence using an in-memory
release list, pack I/O and a simulated Yes. The first result was Older for 0.8.13. Without WM_INFO the recorded
retry applied 0.8.13. Inserting only the 0.8.14 refresh before retry changed the recorded apply to 0.8.14. No
live event timing or real files were used.

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
