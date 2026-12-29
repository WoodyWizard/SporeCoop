---
id: BUG-2151
title: A delayed player pose can attach to the replacement before its first fresh pose
status: open
kind: desync
stage: All
reported: 2026-12-29
source: Isolated session review, December 29
role: guest
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-0109, BUG-0076
---

## Report
On an observing guest, a departing player's last position can populate the replacement's new buffer if that relay arrives after the slot was reassigned but before the first new pose. When the outgoing player's clock was ahead, the replacement's subsequent moves were rejected as old.

## Root cause
mods/coop/net/session.cpp:779-806 advances the host's per-link slot generation on departure. The client clears the roster entry and pose clock at 1300-1311, but only learns of a higher generation from a later pose at 1325-1336. A delayed pose from the old generation therefore passes both checks once the replacement is on the roster. The new generation resets pose_ms_ but does not reset the SnapshotBuffer in session_glue.cpp:2115-2134. That buffer was already recreated at join (1491-1502). net/interp.h:375-395 drops older sender timestamps.

## Fix
Open. Bind the expected generation to the reliable roster transition on capable links, retaining interoperability for older hosts. Also reset the downstream clock and interpolation state whenever the confirmed occupant changes. Check a replacement pose that arrives before the roster update, as well as the delayed old pose.

## Verification
In-memory Session and FakeNet test with a host, an observer, departing A and replacement B. Hold A's last relay at x=111. Leave, reuse slot 2, then release it to the observer before B sends six poses at x=200 through 205. Mirror join and leave resets and push delivered poses into the production SnapshotBuffer. With A's clock 120 s ahead, all six callbacks for B ran but the buffer still ended at x=111. With synchronized clocks, one stale callback still occurred but x reached 205. Delivery during the vacancy or after B's first pose gave zero stale callbacks and x=205 even with the clock gap. This exercises normal packets using simulated clocks and delivery. Native rendering was not exercised.

## History
- 2026-12-29: Opened during the isolated review of c4c41e0d.
