---
id: BUG-2194
title: Repeated co-op warnings can stay invisible indefinitely after their first card is evicted
status: open
kind: bug
stage: All
reported: 2026-12-29
source: Local module review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1691, BUG-1885
---

## Report
Queue a warning followed by five other messages before the next UI build. Retrying the original action every two
seconds can keep that warning invisible even after the other cards expire. Summon Flock is one example with a
two-second throttle in mods/coop/player_rules.cpp:72-81.

## Root cause
mods/coop/notify.cpp:323-348 records the text before the five-card queue limit can evict it. Every repeat less
than 2.5 seconds after the last one advances the timestamp and schedules a refresh only. At lines 164-175 a
refresh for an absent card is silently discarded. The same logic can follow a failed UI allocation or removal of
a visible card.

## Fix
Open. Let identical live cards refresh, but retain the kind and enqueue a replacement when no matching card
exists and the event is still valid. Keep the visible and waiting limits.

## Verification
Executed show, build, tick and animate with a fake clock, queued callbacks and UI objects. With four following
messages the warning was visible at all six retries spaced two seconds apart. With five it was visible at zero
of six. A three-second gap restored it in both cases. No game was launched.

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
