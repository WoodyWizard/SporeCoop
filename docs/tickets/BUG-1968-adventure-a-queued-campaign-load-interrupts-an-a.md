---
id: BUG-1968
title: Adventure: a queued campaign load interrupts an active mission
status: open
kind: bug
stage: Adventure
reported: 2026-12-19
source: BUG-0427 follow-up audit of world.cpp
role: both
versions: 0.8.8.7
fixed_in:
branch: fix/stability-dec19
commits:
tests: adventure_save, world_queue
signature:
docs:
related: BUG-0427, BUG-0854, BUG-0157, BUG-1793
---

## Report
Start a tutorial mission from Galactic Adventures with the Creature test fixture installed.
Request `coop.load Game0 Scalinus` while the captain is playing. The campaign must wait
for the player to leave the mission. A guest receiving a host campaign also uses this queue.

## Root cause
In world.cpp, `in_stage` excludes Scenario and the editor check only included Scenario
submode 1. During play, `via_menu_tick` therefore selected the immediate load path for
other modes. This bypassed the adventure save and quit guards in BUG-0854. A request
held during editing could also leave the queue when playtesting started.

## Fix
Apply the same campaign load guard to incoming worlds, queued requests, the deferred
retry timer and the callback outside Present. Keep the held world and its host so the
usual settle delay and cancellation on Leave still apply. `coop.fix world.adventure_load off`
restores the previous Scenario submode check.

## Verification
`adventure_save` checks the game mode and playable captain eight seconds after the
accepted request, plus the pending load in `coop.status`. `world_queue` checks that a
host world held for an editor is still cancelled when leaving the session.

## History
- 2026-12-19: opened.
