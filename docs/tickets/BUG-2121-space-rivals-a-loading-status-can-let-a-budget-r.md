---
id: BUG-2121
title: Space Rivals: a loading status can let a budget response reach the wrong save
status: open
kind: bug
stage: Space
reported: 2026-12-27
source: Local follow-up review and isolated regression checks
role: guest
versions: 0.8.14 (main at 99cfca9b)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1483, BUG-0709
---

## Report
A guest in a known different Space save can apply co-op money if the last advertised host mode is Load and the host resumes Space before its next state transmission. This window is separate from the fixed editor case.

## Root cause
The guest guard treats Load as no mismatch (host_world.h:84). The host may already have resumed Rivals when it receives K_ASK (space_ext.cpp:172, space_rivalry.cpp:1008). Its K_SET can precede the next periodic position and mode update (coop.cpp:1397-1426).

## Fix
Open. Keep money writes suspended when a confirmed mismatch is followed by a transitional or unknown mode. Validate the destination again when applying the response.

## Verification
Use distinct save IDs, unknown guest budget and a host state reporting Load. Resume Space before processing the guest request. Deliver the answer before a fresh host mode reaches the guest. With simulated delivery at 16 and 32 ms the extracted handlers changed 100000 to 58234. At 60 ms the new state had arrived and the guest kept 100000. No write to a game save was tested.

## History
- 2026-12-27: Opened during follow-up review of main at 99cfca9b. No live gameplay verification or fix yet.
