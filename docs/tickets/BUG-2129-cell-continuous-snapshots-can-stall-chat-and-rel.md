---
id: BUG-2129
title: Cell: continuous snapshots can stall chat and reliable game updates
status: open
kind: desync
stage: Cell
reported: 2026-12-27
source: Local follow-up review and isolated regression checks
role: both
versions: 0.8.14 (main at 99cfca9b)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1309, BUG-0034
---

## Report
At low frame rates in a dense scene the reliable queue can stop making progress while positions and cell snapshots continue. The test observed a delay, not permanent packet loss.

## Root cause
At RTT above 40 ms the regular send budget in net/session.cpp:1386-1389 is 42 packets. The packet builder in net/connection.cpp:193-218 packs unreliable data first. A reliable head that cannot fit the remaining space waits behind repeated full chunks. The extra burst ends once the unreliable queue clears. This can also happen with the previous frame order when snapshots are already queued.

## Fix
Open. Guarantee progress of the oldest eligible reliable message within the frame budget. Preserve the priority of player state, loss adaptation and acknowledgement pacing.

## Verification
Use two Session objects with LinkPace, 125 ms frames, a 300-byte chat message accepted by typed_text, another short message and simulated Cell payloads. With 900 cells per round and zero loss, 5200 chunks and 80 poses arrived in 10 s but neither chat nor any of five reliable food messages arrived. All seven arrived after snapshots stopped. With 250 cells, 240 bytes or 66 ms frames all arrived during the run.

## History
- 2026-12-27: Opened during follow-up review of main at 99cfca9b. No live gameplay verification or fix yet.
