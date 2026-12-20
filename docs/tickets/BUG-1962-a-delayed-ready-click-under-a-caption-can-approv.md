---
id: BUG-1962
title: A delayed Ready click under a caption can approve the following vote
status: fixed
kind: bug
stage: Creature
reported: 2026-12-19
source: F9 audit following BUG-0273 and BUG-1941
role: guest
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: a35d48d2, a7503c19
tests: vote_caption, vote_mode_reset
switch: core.ui_vote_click
signature:
docs:
related: BUG-0273, BUG-1941, BUG-1960
---

## Report
Under a cinematic input lock, a guest clicked Ready on an evolution vote. The host ended it and opened an unrelated action vote immediately. The old click was accepted as consent to the second proposal.

## Root cause
The fallback waits half a second for the native click. It used a widget shared by all votes, without identifying the question or the frame in which it was displayed. A mouse event can also be waiting when the vote changes.

## Fix
Cancel pending input on opening, closing or changing a vote. Recheck the question when the delayed function runs and wait for the new question to be displayed before taking a vote click. Expose the pending click in the test readout so the cross-vote test can confirm the input was registered in the first vote.

## Verification
- FAIL in out/lab/20261219-135506. The next action passed without a second click. The first correction still allowed a click around the redraw in 20261219-135830.
- PASS in out/lab/20261219-140048. The delayed click was observed on the old question. The next vote was still active two seconds later. Two ordinary approvals under the caption and one after it still worked.

## History
- 2026-12-19: opened, corrected in a35d48d2, a7503c19 and verified.
- 2026-12-19: released in 0.8.9.
