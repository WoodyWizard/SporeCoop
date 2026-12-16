---
id: BUG-1847
title: Creature: nest migration forces guest reload black screen and drops or cuts the 25/50 DNA reward
status: open
kind: desync
stage: Creature
reported: 2026-12-16
source: YouTube 3p gameplay stream 9gfLj5tjmq8 (v0.8.8.4, 01:31:48, 02:16:11, 02:37:10)
role: both
versions: 0.8.8.4
fixed_in:
branch:
commits:
tests:
signature:
docs:
related:
---

## Report
Starting nest migration black-screened and reloaded guests (hiding the cursor briefly and re-logging 'appeared in the world'), and guests missed or received halved 25/50 migration DNA when host reached the new nest first.

## Root cause
(1) session_glue.cpp:565-569 aborted evo_inplace whenever host_migration() changed to 1, forcing a full world-share reload despite in-place migration sync in wsync.cpp and nest.cpp; (2) cGoal::GrantDna (0x00C2EAE0) ran outside h_GoalUpdate, so dna.cpp:263 cut host's +25/+50 migration milestone by 1/N via dna_pace_gain; (3) in own_progress mode, wsync.cpp:986 wrote property 0x514A219 = 2 without calling GoalManager::AddGoal (0x00B707A0), so relayed o_JoinNestHerd gave guest 0 DNA.

## Fix
Planned for v0.8.8.5.

## Verification
Pending implementation and test runs.

## History
- 2026-12-16: filed from GitHub/Discord/stream forensic audit.
