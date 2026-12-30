---
id: BUG-2159
title: Adventure late joins cannot replay Collect progress seeded after a leader change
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
related: BUG-1474, BUG-1789, BUG-2158
---

## Report
A follower has already applied the first of two Collect credits. Change the adventure leader to that follower
and let a new captain join before the next pickup. The new leader retains 1/2 while the newcomer receives no
record of that progress. This case needs no pause or pending message.

## Root cause
host_start_fresh_run at adventure.cpp:1908-1922 seeds goal_counts from the live counters.
HostJournal::seed_goal_count in adventure_logic.h:1574-1586 updates the counter without creating a replay entry.
The handoff publishes confirmed Bring values at adventure.cpp:6160-6169. For Collect the K_HELLO response at
5585-5598 can contain a zero sequence WELCOME and empty replay even with a nonzero counter. Repeated requests
cannot recover a missing journal entry before another change to this goal.

## Fix
Open. During promotion, publish replayable absolute goal values for nonzero Collect counters in the current act.
Preserve goal metadata and avoid adding these values twice on peers that already applied them. Exercise an
existing follower and a new visitor with no further goal updates.

## Verification
A native fixture ran the relevant production message handlers, promotion, count seeding and K_HELLO dispatch,
then decoded the targeted WELCOME and replay into a fresh GuestJournal. The new leader had a simulated native
and journal counter of 1, but next_seq was 0 and the joining guest got no goal action. Without promotion the
same accepted pickup produced sequence 1 and a replay of 1. The promoted leader still counted a subsequent
pickup to 2. Transport and native counter reads were simulated. Confirm actual UI convergence in a live
adventure.

## History
- 2026-12-29: Opened from the local review of c4c41e0d. No live game test yet.
