---
id: BUG-2136
title: Space: partner ship flags may apply twice or stay stale after a replacement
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
related: BUG-1785
---

## Report
A single partner ship flag update can be applied twice. When a replacement ship reuses the same address or a queued task is cancelled, the applied-state cache can disagree with the actual ship.

## Root cause
The message path schedules an individual flag write (space_msg_combat.cpp:205). The frame path also schedules a mask delta and records the intended value as applied before the setter runs (spacecoop.cpp:4126). Cache identity uses a pointer and mask. A recycled pointer can compare equal and cancellation can skip the write.

## Fix
Open. Use one application path. Separate pending and applied state, validate the current player and ship generation on execution and commit only after the write. Re-evaluate cancelled work. Keep application outside Present.

## Verification
With extracted event and frame paths, the current epoch queue and a simulated ship, a single bit change scheduled two setter calls. Replacing the ship at the same address left the actual mask at zero with a cached mask of two. An intervening empty frame restored the expected result. Cancelling the flush also left the cache ahead of the ship. Verify lifecycle ordering, cancellation and replacement in live Space.

## History
- 2026-12-29: Opened from isolated checks at c4c41e0d. No live gameplay reproduction yet.
