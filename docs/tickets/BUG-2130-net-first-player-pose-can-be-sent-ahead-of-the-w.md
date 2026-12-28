---
id: BUG-2130
title: Net: first player pose can be sent ahead of the welcome message
status: open
kind: bug
stage: All
reported: 2026-12-27
source: Local follow-up review and isolated regression checks
role: guest
versions: 0.8.14 (main at 99cfca9b)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1801
---

## Report
A guest can miss the first pose when the host accepts a join on a position update frame. Subsequent updates are unaffected.

## Root cause
The frame now queues the unreliable position before flushing (coop.cpp:1401-1426). The builder orders it ahead of the reliable WELCOME (net/connection.cpp:193-218). The receiver correctly discards state before WELCOME at net/session.cpp:1095-1097.

## Fix
Open. Send the welcome before the first pose for a newly accepted peer or explicitly schedule a fresh pose after acceptance. Keep the pre-welcome receive guard intact.

## Verification
Simulate two sessions without loss. Process HELLO and queue a position in the same host frame, then wait three 16 ms frames. One connection event but zero poses arrived. The old ordering produced one pose by 48 ms, as did the control where the guest had already joined.

## History
- 2026-12-27: Opened during follow-up review of main at 99cfca9b. No live gameplay verification or fix yet.
