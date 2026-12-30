---
id: BUG-2188
title: A replacement guest can inherit the departed reporter exception on a delayed DNA goal
status: open
kind: desync
stage: Creature
reported: 2026-12-29
source: code review
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-0205, BUG-0422, BUG-1809, BUG-2185
---

## Report
In Creature Together with individual progression, the host receives a species
goal while its avatar is unavailable. If the reporter leaves and another player
takes the same slot before the host returns, that newcomer gets the reporter's
exception to the live progression check. The host can send DNA to the replacement
even before its first report.

## Root cause
mods/coop/social.cpp:3956-3972 stores the source slot in OwedGoal. Player cleanup
at 1989-2011 does not invalidate this attribution. The later payout at 3417-3439
passes the old slot as include_guest. share_own_progress_goal at 891-905 accepts
that slot without live_dna. A missing peer state passes the earlier not-elsewhere
check (host_world.h:187-190). own_progress.cpp:1003-1015 sends a direct gain.
This has a longer lifetime than the one-frame solo event in BUG-2185 and the
team reward still belongs to the remaining eligible teammates.

## Fix
Open. Bind the reporter exception to the original participant identity and verify it
at payout. Preserve valid team credit and deduplication even when that participant
has disconnected. Test both a new occupant and a legitimate rejoin.

## Verification
A native fixture ran the actual social player cleanup, owed-goal loop, world
predicate, host_goal_pay and share_own_progress_goal. It seeded a valid 25 DNA
alliance goal, applied leave and join cleanup for slot 1 and returned the host's
avatar with the matching alliance. The gain sink recorded 25 for the unreported
replacement, 25 for a live teammate and 0 for an unrelated unreported peer.
Repeating the same goal sent no more DNA. This checks recipient selection only.
Network delivery and final balances require a live test.

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
