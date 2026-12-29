---
id: BUG-2133
title: Space: a late restore reply leaves subsequent colony progress blocked
status: open
kind: desync
stage: Space
reported: 2026-12-29
source: Local follow-up review and isolated native model
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1578, BUG-2124, BUG-2125
---

## Report
The guest can finish restoring a planet after the host stops retrying. The host then preserves the old list but refuses later valid progress from this guest within the same restore scope.

## Root cause
After six retries the host sets timed_out and clears active (space_logic.h:3165). The reply matcher requires active (3190). Protection still applies (3069), so kept_roster and layout admission stay blocked (space_map.cpp:1025,2354). The late reply is deliberately ignored by the current unit test in tests/space_tests.cpp:4235. The gap is recovery after that point.

## Fix
Open. Separate stopping retries from abandoning the operation. Accept an exact late tagged reply for an unchanged outstanding transfer, or explicitly resynchronize. Keep stale or unrelated replies rejected, including after a reconnect. Offer a recovery path for untagged peers.

## Verification
Start one tagged restore and make the current planet wait. Simulate the guest becoming ready after six or seven intervals of 10.1 seconds. Send the correct reply, then report a second planet and layout. At 60.6 seconds the host accepted the reply and persisted both IDs and layouts twice. At 70.7 seconds it persisted only the original one. An incorrect tag was rejected in both controls. This used production transfer classes and simulated engine readiness. Live timing and frequency remain unverified.

## History
- 2026-12-29: Opened from isolated checks at c4c41e0d. No live gameplay reproduction yet.
