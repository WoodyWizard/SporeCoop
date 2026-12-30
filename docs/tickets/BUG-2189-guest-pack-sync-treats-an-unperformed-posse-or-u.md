---
id: BUG-2189
title: Guest pack sync treats an unperformed posse or UI addition as complete
status: open
kind: desync
stage: Creature
reported: 2026-12-29
source: code review
role: guest
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1256, BUG-1827
---

## Report
A guest receives a valid pack owner entry for a live proxy. If Creature UI or
the noun manager is missing just when the first deferred addition runs, the
corresponding pack card or posse entry is skipped. Routine sync and later owner
snapshots do not revisit the missing step while the binding stays valid.

## Root cause
mods/coop/npc.cpp:2364-2422 binds the proxy before posting the callback. The
callback checks the noun manager and UI independently. Neither failed lookup
clears the binding or records unfinished work. Subsequent passes skip every
bound id at 2383. guest_tick at 4871 and set_guest_pack_owners at 7466-7472
both use this same path. LiveRef checks correctly protect replacements but
say nothing about whether an addition was performed.

## Fix
Open. Track pending and applied state separately for each addition or reconcile
actual membership before retrying. Keep identity and ownership checks in the
deferred callback. Avoid duplicate cards, duplicate membership and resurrection
after dismissal.

## Verification
A native fixture compiled guest_pack_sync, GuestPackAdd, set_guest_pack_owners
and mirror::Registry with a deferred queue, a stable live proxy and counting
UI and noun services. With both services available there was one call to each.
Missing only the UI at the first callback left zero card calls and one noun
call. Missing only the manager yielded the reverse. Each result persisted over
ten more ticks and two refreshed owner lists. The fixture tests sync recovery.
The frequency of a missing service or independent native repair needs a live
editor or loading transition test.

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
