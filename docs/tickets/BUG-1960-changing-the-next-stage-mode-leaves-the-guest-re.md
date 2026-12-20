---
id: BUG-1960
title: Changing the next stage mode leaves the guest Ready button and vote count stale
status: fixed
kind: desync
stage: Civ
reported: 2026-12-19
source: F9 three-player audit following BUG-1817 and BUG-1957
role: guest
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: ab9022a8
tests: vote_mode_reset
switch: core.vote_reset
signature:
docs:
related: BUG-1817, BUG-1957
---

## Report
In a three-player Civ session the host proposed Space. One guest approved while the third player waited. When the host changed the proposed rules from Together to Rivals, the first guest still saw Not ready and two approvals. Pressing once failed to reconfirm the new mode.

## Root cause
The host reset all guest flags on the mode change. Clients kept their own flags through lobby snapshots. A repeat of an already active vote did not signal the reset.

## Fix
Mark the mode change once in the existing reliable vote flags. Clear local readiness on receipt. Repeated timer broadcasts do not carry this bit. Older clients ignore the bit.

## Verification
- FAIL in out/lab/20261219-135414. The requester saw 1/3, the guest who had already voted saw 2/3 and could not approve again with one click.
- PASS in out/lab/20261219-135830. All three screens showed Rivals and 1/3. One fresh click returned the vote to 2/3, still waiting for the last guest.

## History
- 2026-12-19: opened, corrected in ab9022a8 and verified.
- 2026-12-19: released in 0.8.9.
