---
id: BUG-2158
title: Adventure leader handoff drops confirmed Collect credit while the new leader is paused
status: open
kind: desync
stage: Adventure
reported: 2026-12-29
source: Local gameplay review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1789, BUG-2100
---

## Report
During a two-item Collect objective, have a captain open Esc. Let another captain collect the first item, then
transfer leadership to the paused player after the commit has arrived but before resuming. The new leader can
count the second pickup as only the first, risking a blocked goal with limited items.

## Root cause
GuestJournal::enqueue in adventure_logic.h:1870-1893 preserves an independent confirmed count only for Bring. In
state 4, guest_journal_tick in adventure.cpp:5451-5456 leaves Collect pending. On promotion, apply_leader_info
(6143-6169) extracts Bring holds, then reset_guest_run_state (1375-1386) clears the journal and native queue.
host_start_fresh_run (1902-1922) only finds the older native count. The old leader has already accepted the
item. Its count is no longer available to the new journal.

## Fix
Open. Carry the latest authoritative absolute Collect count for the current mission and act across a genuine
handoff, including pending commits and queued native work. Restore it once on resume. Keep a genuine adventure
restart isolated.

## Verification
An isolated C++ check exercised the production K_PROPOSE_DELTA and K_COMMIT branches, GuestJournal,
apply_leader_info, the native count seeding loop and a later proposal. State 4 held one decoded Collect commit
for 1/2. After promotion there was no restoration job and the next distinct pickup produced 1/2. In state 3 with
the same commit applied before promotion, the next pickup gave 2/2. A paused Bring control queued one restore
job and also reached 2/2. Native counts, play state and transport were simulated. Check item availability and
the objective HUD in a live session before inferring an unrecoverable mission.

## History
- 2026-12-29: Opened from the local review of c4c41e0d. No live game test yet.
