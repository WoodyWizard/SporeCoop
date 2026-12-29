---
id: BUG-2143
title: Space: a joining guest can replay an older shared city layout after the current one
status: open
kind: desync
stage: Space
reported: 2026-12-29
source: Local follow-up review and isolated native model
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1647, BUG-1733, BUG-1736, BUG-1787
---

## Report
In Space Together, a guest joining after two edits to a shared colony can end up seeing the earlier building layout. A host and the newly joined guest can then keep different layouts even with ordered, lossless delivery.

## Root cause
On a shared city edit, space_map.cpp:2333-2348 stores the guest's layout by owner and planet and applies it to the host. A later host edit updates the host layout and its broadcast hash, while the old guest copy stays in the partner cache. K_ROSTER_REQ (2296-2316) queues the current host layout first and the cached partner layout second. The receiving guest treats the differing second layout as a fresh shared edit and queues it for application (2384-2400, 632-642). Each planet keeps only the last queued edit. The unchanged hashes suppress subsequent correction (1277-1301).

A second source of stale replay is the copy captured at enqueue time. When the target already has more than 256 reliable messages pending, the paced queue waits (1255-1273) while a newer layout can go through the ordinary broadcast. Draining the queue then sends the old snapshot last.

## Fix
Open. Resolve one current source per shared planet. Once the host has applied a guest edit, avoid replaying the older owner-specific layout over a newer host version. Preserve still-pending edits and separate non-shared partner colonies. Queue a planet reference with its owner and session context, then resolve or validate the current layout before sending. Keep pacing and peer isolation.

## Verification
Use one off-planet shared colony. Guest 1 edits it to one building and stays connected. The host applies it, then edits the same city to two buildings before guest 2 requests layouts. The extracted request, paced send, hash, wire, assembler, receive and shared-apply paths sent building counts [2, 1]. Guest 2 ended at 1 while the host kept 2. Three later periodic passes emitted no correction. Host-only and unchanged-layout controls ended at [2, 2] and [1, 1] across the two copies.

Separately, request a one-building layout and change it to two before the queue drains. With zero pending messages the delivery order was [1, 2]. At 257 pending followed by zero it was [2, 1]. This native model simulated game records, callbacks and queue pressure. Verify the final in-game buildings on both copies in a live Space Together session.

## History
- 2026-12-29: Opened from isolated checks at c4c41e0d. No live gameplay reproduction yet.
