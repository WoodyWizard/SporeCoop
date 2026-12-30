---
id: BUG-2206
title: Space finale loses the pending Staff of Life if the only Core visitor leaves before reward processing
status: open
kind: bug
stage: Space
reported: 2026-12-29
source: Local module review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests: finale_departure.py (local source harness)
signature:
docs:
related: BUG-0198, BUG-0706, BUG-1415
---

## Report
In a three-player Together game, one guest enters the galactic Core alone. A second player away
from the gate receives the announcement while their cargo is being restored or a cinematic is
playing. The visitor leaves before the second player's reward can run. The host and the other
guest stay in the same world. When the hold or UI becomes ready, the player gets no Staff of Life.
The intended shared reward for players away from the gate is described in `docs/09-coop-design.md:121`.

## Root cause
* In `mods/coop/space_finale.cpp:781-786,494-517`, a valid `K_REACHED` records the visitor in
  `g_reached_by`. For a recipient away from the gate, `reward_tick` is responsible for the gift.
* Lines 523-553 return before scheduling while busy or restoring. The held reward is recorded
  at lines 449-455 only when a restore is detected **inside an already scheduled callback**.
  A restore already in progress at the first reward tick leaves no independent reward record.
* `mods/coop/session_glue.cpp:2081-2090` invokes `player_life::forget_all` on departure. The
  finale handler (82-83) correctly removes the peer and name. Without another visitor or the
  local entered flag, all later reward ticks have lost the only record of the earned gift.

## Fix
Open. Record an outstanding Together gift for the recipient's current world when an eligible
Core entry arrives. Keep it separate from live player IDs. Consume it once the game confirms
the tool flag. Preserve the solo-save, Rivals, cinematic and cargo gates, and invalidate the
outstanding reward on world replacement. Do not keep a departed ID that can be reused.

## Verification
Local `out/review-main-c4c41e0d/modules/space/finale_departure.py` and `finale_departure.log`.
The harness runs the production message handler, player cleanup registry, reward ticks and
deferred gift callback. It stubs the game flags, UI, cargo readiness and tool message.
* Ready immediately and restore with the visitor present each gave exactly one tool message.
* With the same accepted entry, departure during restore or while busy gave zero tool messages
  in 40 subsequent ticks. The held flag was false. Rivals correctly gave no shared reward.

No game run. Add a three-player case where the remaining player sees the announcement, the
visitor leaves and cargo restoration finishes before checking the Staff and achievement.

## History
- 2026-12-29: Opened after reproducing loss of a deferred Together reward against main c4c41e0d.
