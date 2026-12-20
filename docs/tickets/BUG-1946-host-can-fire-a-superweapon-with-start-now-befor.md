---
id: BUG-1946
title: Host can fire a superweapon with Start now before the other player votes
status: fixed
kind: bug
stage: Civ
reported: 2026-12-19
source: F9 audit following BUG-1817 and BUG-1818
role: host
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: c4afcbf0
tests: vote_buttons, civ_sw_vote
switch: core.vote_start
signature:
docs:
related: BUG-1798, BUG-1817, BUG-1818, BUG-1957
---

## Report
With superweapon voting enabled, the host asked to fire type 3 and pressed Start now before the guest answered. The vote ended immediately. The guest lost Veto and the game charged 2000. Starting an ordinary action also claimed that a world transfer had begun.

## Root cause
The lobby shared one button between world transfers and finishing a vote. Every vote exposed the force-start path. The explicit timeout and veto checks never ran on that path. Classification also depended on searching localized text.

## Fix
Pass the requester from the two Civ callers. Keep Start now for ordinary votes and gate the host command with the same rule. Give Ready and Veto the full row during superweapon votes. Keep world transfers on their own action and exclude Join Adventure from the vote row. Tests that previously forced approval now ask the other players to vote.

## Verification
- FAIL in out/lab/20261219-134500 and 20261219-135011. Clicking Start now spent 20000 -> 18000 before the guest could vote. The ordinary action announced a world transfer.
- PASS in out/lab/20261219-135243. No force button, no forced command, Veto left 20000 intact. A fresh approval spent 2000 exactly once on both machines. An ordinary action kept Start now, with no transfer notice.

## History
- 2026-12-19: opened, corrected in c4afcbf0 and verified.
- 2026-12-19: released in 0.8.9.
