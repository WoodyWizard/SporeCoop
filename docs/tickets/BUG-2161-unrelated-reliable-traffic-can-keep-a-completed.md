---
id: BUG-2161
title: Unrelated reliable traffic can keep a completed world share in flight
status: open
kind: bug
stage: All
reported: 2026-12-29
source: World and session review, December 29
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-0405, BUG-1435, BUG-1368
---

## Report
The host can keep treating a guest as still receiving its world even after every world message was acknowledged. Later lobby or gameplay messages on the same link can hide the guest's transition from the menu into the stage and delay recovery.

## Root cause
mods/coop/world.cpp:3357-3368 tracks a drain after sending MSG_WORLD_DONE. The loop at 3399-3417 waits for Session::Link::pending to reach zero or a 600 s timeout. This counts the whole connection (net/session.cpp:442-454), including messages queued later. share_in_flight at world.cpp:1027-1039 includes the drain. While it exists, session_glue.cpp:589-620 resets both timing anchors and ignores the guest's menu transition. This also affects the departure check at 817-843 and the Civ barrier in host_busy.cpp:283-308. Lobby updates run every second even without gameplay changes (session_glue.cpp:898-926).

## Fix
Open. Track the reliable delivery boundary through the final world message for the specific connection. Ensure any earlier gaps are also acknowledged. Ignore subsequent unrelated messages and discard the boundary when that connection leaves. Exercise both sustained overlap and a short overlap covering the entire menu transition.

## Verification
An isolated C++ fixture used Session, FakeNet, world_rx::Transfer, the production world drain, share_in_flight and load_wait logic. Send one 1000-byte file on a lossless link with 50 ms frames. Report the guest in the menu until t=6 s, then in the host stage. At 200 ms RTT with lobby messages every 1.05 s, all world packets were acknowledged by 0.20 s and the wait ended at 6 s. Add a changing shared-resource total every 150 ms during the first 10 s. The same world ACK time yielded drain release at 10.15 s and load wait ending at 130.20 s. At 1200 ms RTT, lobby messages alone kept the drain until its 600.05 s timeout, versus 1.20 s without lobby updates. Resource changes, network timing and modes were simulated. No game load or filesystem was involved.

## History
- 2026-12-29: Opened during the isolated review of c4c41e0d.
