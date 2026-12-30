---
id: BUG-2162
title: Adventure leadership changes let captains count the same Move To landmark twice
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
related: BUG-2100, BUG-1789
---

## Report
In a Move To goal requiring two distinct landmarks, let one captain visit a landmark, switch leaders and have a
different captain visit that same landmark. The shared journal can reach two credits with just one distinct
landmark.

## Root cause
The K_PROPOSE_DELTA path at adventure.cpp:5686-5690 relies on GoalVisitedTracker for per-object uniqueness. A
received K_COMMIT carries object_id but guest processing at 5708-5723 does not retain a set of credited objects.
Both reset_guest_run_state and host_start_fresh_run clear g_goal_visited (1385 and 1932). The seed loop restores
the count without reconstructing the visited set. The next leader can therefore accept a duplicate positive
delta from a different captain. The distinct-object rule is documented in adventure_logic.h:1124-1149 and
tests/adventure_tests.cpp:2233-2245.

## Fix
Open. Preserve the set of credited landmark identities during a same-mission leadership change, including the
visitor replay needed to reconstruct it. Scope the set to the original act and goal. A fresh run must permit
visits again.

## Verification
Used the production K_PROPOSE_DELTA, K_COMMIT and promotion handlers with an in-memory session model. A Move To
goal required two landmarks. The old leader accepted landmark 1234 and the follower applied count 1 before
promotion. A proposal for 1234 by a second captain raised the new leader to 2. Without promotion it stayed at 1.
A different landmark 2345 after promotion correctly produced 2. No pending credit or paused state was needed.
The fixture supplied stable nonzero landmark IDs and simulated native goal counters. Verify the native trigger
and completion screen on two distinct authored landmarks.

## History
- 2026-12-29: Opened from the local review of c4c41e0d. No live game test yet.
