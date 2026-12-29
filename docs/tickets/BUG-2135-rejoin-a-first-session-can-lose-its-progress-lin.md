---
id: BUG-2135
title: Rejoin: a first session can lose its progress link on a recovery slot or exit read failure
status: open
kind: bug
stage: All
reported: 2026-12-29
source: Local follow-up review and isolated native model
role: guest
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1135, BUG-1498, BUG-2122
---

## Report
In a first session without a persistent entry yet, one failed recovery-slot read after a crash or one failed kept-file read during exit can break the link to the original host-side progress on restart.

## Root cause
read_slot in rejoin.cpp:88 returns zero both for absence and for an I/O error. The normal kept-file retry cannot recover an entry that was never persisted. On clean exit disk_put (157) returns without recording a failed update. SessionState::clear (rejoin_kept.h:404) then clears the recovery slot regardless of the write outcome.

## Fix
Open. Distinguish temporary unavailability of a recovery slot from an absent or unrelated entry. Use bounded retries, propagate persistence success and keep a recoverable association for the matching host and profile until the clean-exit save is confirmed. Preserve explicit forget and retention rules.

## Verification
Use the current SessionState and a fake I/O adapter. Remember another host and start a first session with a new host. Restart after a crash with one failed recovery read, then test separately with one kept-file read failure during a normal exit. In both cases the next launch used a different identity. Both no-error controls recovered the original and the other host was unchanged. Validate with isolated Win32 sessions.

## History
- 2026-12-29: Opened from isolated checks at c4c41e0d. No live gameplay reproduction yet.
