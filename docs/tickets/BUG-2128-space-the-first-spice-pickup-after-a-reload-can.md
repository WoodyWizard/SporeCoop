---
id: BUG-2128
title: Space: the first spice pickup after a reload can be lost on an unchanged snapshot
status: open
kind: desync
stage: Space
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
related: BUG-1039, BUG-0822
---

## Report
A pickup can be undone when the first host update in a new world epoch looks identical to the previous one. This requires an ongoing session.

## Root cause
The host restarts scanning but retains g_sent and g_last_send across epochs at space_planets.cpp:165-194. The guest clears g_gc at lines 338-348 and has no baseline for deductions until the first fresh snapshot.

## Fix
Open. Force a fresh snapshot on a confirmed new epoch or new guest and reconcile collections while the baseline is pending. Cover a reload with identical and changed amounts.

## Verification
Load again after one second with three cities and 12 spice in the first. In the handler simulation, collecting 10 before the first full update emitted no K_SPICE_TAKEN and the next snapshot left 12 on both sides. Changing a neighboring city on load induced a snapshot and both sides ended at 2.

## History
- 2026-12-27: Opened during follow-up review of main at 99cfca9b. No live gameplay verification or fix yet.
