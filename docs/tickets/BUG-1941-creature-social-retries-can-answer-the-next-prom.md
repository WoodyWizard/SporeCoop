---
id: BUG-1941
title: Creature social retries can answer the next prompt or play a replaced ability
status: fixed
kind: bug
stage: Creature
reported: 2026-12-19
source: Gameplay audit following BUG-1842 and BUG-1859
role: guest
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 6870cee1, 11a5e0f8
tests: tests/social_tests.cpp
switch: none (native handler comparison against 8154ac1d)
signature:
docs:
related: BUG-1842, BUG-1859, BUG-1942
---

## Report
A guest presses Dance as the previous animation ends. If a Charm prompt comes in before the animation clears, the guest can spend the next round on Dance without touching a button. A rebuilt ability list can also put a different move at the queued index.

## Root cause
The 1.2 s retry remembered an ability index, NPC and expiry. It survived a prompt change or fresh engagement with the same NPC. The retry passed the old index straight to PlayAbility and read its descriptor afterwards.

## Fix
Tie a retry to the current round, creature, ability type and social kind. Clear it on a fresh engagement. Revalidate the index, social descriptor and identity before playing, and copy the reply fields before entering the game. A duplicate announcement for the same round preserves the pending press.

## Verification
- FAIL at 8154ac1d in `out/dec19c/early/before.log`. The production act_index, prompt and guest retry paths with a simulated ability table sent Dance into the next round, sent a replacement attack or Pose, and called the native stub even for a removed slot. The probe also caught a stale reply on a fresh engagement.
- PASS in `out/dec19c/early/after.log` with ASan and UBSan. No native play or send in those cases. A matching retry still plays and sends exactly once with or without a duplicate prompt. Portable tests passed in `out/dec19c/early/social_tests.log`. No live crash was observed or required.

## History
- 2026-12-19 Reproduced on a native harness with simulated game objects, corrected in 6870cee1 and covered by the native unit suite.
- 2026-12-19: released in 0.8.9.
