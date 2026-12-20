---
id: BUG-1957
title: Guest requesting a superweapon sees the wrong Ready action and vote count
status: fixed
kind: desync
stage: Civ
reported: 2026-12-19
source: F9 voting audit following BUG-1817 and BUG-1946
role: guest
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 2a15f996
tests: civ_sw_vote, vote_buttons
switch: core.vote_ready
signature:
docs:
related: BUG-1817, BUG-1946
---

## Report
The guest asking to fire a superweapon was ready on the host. Its own game offered I'm ready and displayed zero ready players.

## Root cause
The guest initialized every incoming vote to false. Every reliable lobby snapshot then kept this local value, including the opening snapshot that marked the requester ready.

## Fix
Use the host's opening ready state for this vote until the guest explicitly responds. After a local button press, preserve the local choice through delayed lobby snapshots.

## Verification
- FAIL in out/lab/20261219-135011. The guest saw 0/2 with the host at 1/2, four seconds into the vote.
- PASS in out/lab/20261219-135243. Both see 1/2, then 0/2 and 1/2 as the requester withdraws and renews approval. Both host and guest requests fired only the selected type for 2000.

## History
- 2026-12-19: opened, corrected in 2a15f996 and verified.
- 2026-12-19: released in 0.8.9.
