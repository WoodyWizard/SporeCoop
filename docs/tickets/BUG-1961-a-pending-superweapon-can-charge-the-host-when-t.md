---
id: BUG-1961
title: A pending superweapon can charge the host when the guest who requested it leaves
status: fixed
kind: bug
stage: Civ
reported: 2026-12-19
source: F9 voting review following BUG-1946 and BUG-1957
role: host
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 5465d747, f71a78d9, 99d289bf
tests: civ_sw_leave, civ_sw_leave_paused, civ_sw_vote
switch: core.vote_requester
signature:
docs:
related: BUG-1468, BUG-1946, BUG-1957
---

## Report
With separate Civilization wallets, a guest asks to fire a superweapon and leaves. The host can still approve the request, paying 2000 from the host's own wallet. An already approved action can also wait for a pause to end.

## Root cause
The pending action kept only the guest's slot. Leaving moves the wallet out of the live player table. PayAs then falls back to the shared treasury for an unknown wallet. A new player can also inherit the same slot before the action runs.

## Fix
Bind a guest weapon to the requester's join serial. Cancel the vote on the next host tick if that join ended. Check the same serial inside the action after the busy gate, even when another vote has replaced the active vote state. Leave the wallet fallback intact for connected legacy players.

## Verification
- FAIL in out/lab/20261219-135414 and out/lab/20261219-135604. Leaving before approval and leaving during the pause both caused the host balance to fall from 10000 to 8000.
- PASS in out/lab/20261219-135830. Both civ_sw_leave and civ_sw_leave_paused left the host at 10000 with no weapon fired. The normal civ_sw_vote control charged one shot after consent. Both games reported zero faults.

## History
- 2026-12-19: reproduced, fixed and verified.
- 2026-12-19: released in 0.8.9.
