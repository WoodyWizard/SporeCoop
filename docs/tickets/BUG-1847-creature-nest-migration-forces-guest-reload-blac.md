---
id: BUG-1847
title: Creature: nest migration forces guest reload black screen and drops or cuts the 25/50 DNA reward
status: fixed
kind: desync
stage: Creature
reported: 2026-12-16
source: YouTube 3p gameplay stream 9gfLj5tjmq8 (v0.8.8.4, 01:31:48, 02:16:11, 02:37:10)
role: both
versions: 0.8.8.4
fixed_in: 0.8.8.5
branch:
commits: 650e07b3, faeb0683
tests: make test, migration
switch: none (always-on Together migration behavior)
signature:
docs:
related:
---

## Report
Starting nest migration black-screened and reloaded guests (hiding the cursor briefly and re-logging 'appeared in the world'), and guests missed or received halved 25/50 migration DNA when host reached the new nest first.

## Root cause
(1) session_glue.cpp:565-569 aborted evo_inplace whenever host_migration() changed to 1, forcing a full world-share reload despite in-place migration sync in wsync.cpp and nest.cpp; (2) cGoal::GrantDna (0x00C2EAE0) ran outside h_GoalUpdate, so dna.cpp:263 cut host's +25/+50 migration milestone by 1/N via dna_pace_gain; (3) in own_progress mode, wsync.cpp:986 wrote property 0x514A219 = 2 without calling GoalManager::AddGoal (0x00B707A0), so relayed o_JoinNestHerd gave guest 0 DNA.

## Fix
Removed the Creature migration world-share reload abort in session_glue.cpp:565-569; registered migration goal via GoalManager_AddGoal in wsync.cpp before writing 0x514A219 = 2; added nest::in_local_migrate() and nest::consume_migrate_dna() plus active migration goal DNA detection so +25/+50 migration milestones are never cut by 1/N pace and are credited in own_progress mode; updated coop_migration.py for Together kKindMigrate sync.

## Verification
- FAIL migration in out/lab/20261216-170158 (host-first kKindMigrate already moved guest herd before test teleport; async cGoal::GrantDna fired after CRG_ClaimNest).
- PASS migration in out/lab/20261216-171202 (guest claims nest with CRG_ClaimNest, 0 faults, host herd synced, full +25 DNA credited on both).

## History
- 2026-12-16: filed from GitHub/Discord/stream forensic audit.
- 2026-12-16: fixed in 650e07b3, faeb0683 and verified for 0.8.8.5.
