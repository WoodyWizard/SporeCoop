---
id: BUG-1828
title: Space: deferred contract tools bypass rank and personal cargo checks, and owed rewards mutate inventory inside Present
status: fixed
kind: bug
stage: Space
reported: 2026-12-13
source: Ticket regression audit (BUG-0694, BUG-1037, BUG-1415, BUG-1785, BUG-1814)
role: both
versions: 0.8.8.3
fixed_in: unreleased
branch: fix/ticket-regressions
commits: 52be01a7
tests: tests/space_tests.cpp, tools/tests/coop_space_reward_away.py, tools/tests/coop_space_owed_contracts_off.py, tools/tests/coop_space_grant_restore.py, space_reward_away, space_owed_contracts_off
switch: none (the native probe runs the original and corrected payout functions with a simulated frame boundary)
signature:
docs: docs/re/space.md#space-badges
related: BUG-0694, BUG-1037, BUG-1415, BUG-1785, BUG-1814
---

## Report
A rank-zero guest in an editor could receive the host's rank-three Shield. A guest who qualified
could miss a reward when the host had all the tools, or when the guest already had the proposed
tool. Restore timing made two identical contracts give different results.

## Root cause
In 15503125 the immediate path checked the recipient's rank and cargo. The delayed path stored
only the host's suggested hash, skipping zero entirely. The badge restore and cargo restore can
finish independently. Both the regular and disabled-feature ticks applied owed money and inventory
changes inside Present even though immediate contract results ran outside the frame. This is a
timing risk. The probe did not reproduce a game crash.

## Fix
Keep the contract type and proposed hash. Use one selection rule for both paths, waiting for
the player's own badge table and cargo. Prefer a missing proposed tool in the contract's list,
then the first missing eligible tool. Settle money once, independently of the tool wait. Mission
rewards keep their original item keys. Both ticks schedule a single main-loop callback which
rechecks the Space world before changing the game. The lab uses the game's own GiveBadge and
HasTool to check the rank gate and the personal fallback.

## Verification
- FAIL on 15503125 and PASS on the fix: out/ticket-audit/space-before.log and
  out/ticket-audit/space-after.log. The native ASan/UBSan probe ran the production result and
  owed-reward functions with a simulated inventory, badge restore, frame queue and epoch. It
  checked rank zero, a missing host proposal, an already owned tool, a pending badge restore,
  a mission item, one money payment and a world change between scheduling and payout.
- PASS: out/ticket-audit/space-tests-final.log (space_tests, ASan and UBSan).
- PASS in out/lab/20261213-214757 and out/lab/20261213-215132. Rank zero did not receive Shield, rank three received it without a host proposal, and a rank-two guest received Laser 2 while contracts were disabled.
- PASS in out/lab/20261213-215602 after a separate slow restore race was fixed in BUG-1836.

## History
- 2026-12-13: opened and reproduced in the ticket regression audit.
- 2026-12-13: fixed in 52be01a7 and checked with native regressions.
