---
id: BUG-1839
title: Space: badge rejoin test treats shared discovery progress as guest-only
status: fixed
kind: test
stage: Space
reported: 2026-12-13
source: Regression of BUG-0786 after BUG-1672 and BUG-1734
role: both
versions: 0.8.8.3
fixed_in: unreleased
branch: fix/ticket-regressions
commits: 4aecd99e
tests: space_badges_rejoin
switch: none (test fixture only)
signature:
docs:
related: BUG-0786, BUG-0956, BUG-1672, BUG-1734
---

## Report
The test failed because the host also earned the guest's exploration badge. Conversely a guest
loading the host's identical progress could satisfy the old check without restoring personal data.

## Root cause
The test raised exploration event 2. Together intentionally shares that event. The counter and
earned badges were therefore unsuitable for distinguishing the host and guest.

## Fix
Raise the guest's mission counter directly. Event 4 is excluded from the general progress relay
because real mission completions have a separate message. Check that the host's counter stays
unchanged and that it never earns the guest badge, including earlier steps of a badge chain.

## Verification
- FAIL in out/lab/20261213-215834. Both games earned B8E0B056 from the guest's progress.
- PASS in out/lab/20261213-220001. The guest restarted, rejoined and restored its mission
  counter of 60 with the earned badge. The host kept its own state. This run used rank zero.

## History
- 2026-12-13: reproduced in two games and fixed in 4aecd99e.
