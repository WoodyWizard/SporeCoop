---
id: BUG-2148
title: Civ planner updates can replay in reverse order as the host closes a shared city
status: open
kind: bug
stage: Civ
reported: 2026-12-29
source: Post-release code review and isolated frame-order model
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1581, BUG-1726, BUG-1727, BUG-1782
---

## Report
Two edits of one shared capital by the same guest can reach the host in order and execute in reverse. A second building rotation that arrives on the first frame the host detects its planner is closed can be overwritten by the first one.

## Root cause
The guest sends a planner update on closing its planner after rotating a building (mods/coop/civ.cpp:1773-1799,1910-1920). While the host edits the same city, `host_apply_planner_sync` stores the first update in `g_held_planner_syncs` (5833-5842). The ordering check in `on_message` only checks `g_held.q` and explicitly excludes planner updates from the normal planner hold (6760-6783).

On the first frame with no open planner, `run_frame_phases` runs receive before stage ticks (coop_state.h:34,51 and coop.cpp:1117,1366). The second update can therefore run immediately (civ.cpp:6275-6283), then the stage tick drains the older update (4956,6249-6261). Both rotations pass the same ownership and building checks and reach the setter (5898-5904).

## Fix
Open. Keep newer planner updates behind pending ones for the same live city and world until replay. Preserve the identity and epoch checks. Exercise both sides of the closing frame and verify that consecutive edits each apply exactly once.

## Verification
Use Together with one shared capital, a house at a fixed position and no other queued city orders. Keep the host planner open while the first guest update rotates the house to 90 degrees. Deliver a second update rotating that house to 180 degrees.

- On the first host frame that reports the planner closed, the rotation setter receives 180 then 90 degrees. The older value wins.
- One frame earlier both updates wait and replay as 90 then 180. One frame later the first update has already replayed and the order is also correct.

The isolated model used the production frame order, message codec, extracted host dispatch, hold and replay, building lookup and rotation path. It simulated planner state and one live city, recording setter arguments instead of invoking the game. No packets were reordered or rejected. A live two-player check of the closing frame remains open.

## History
- 2026-12-29: Opened after the isolated check at c4c41e0d.
