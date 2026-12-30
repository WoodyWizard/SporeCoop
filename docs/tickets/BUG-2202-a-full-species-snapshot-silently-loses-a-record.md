---
id: BUG-2202
title: A full species snapshot silently loses a record when the host adds its missing home species
status: open
kind: desync
stage: Creature
reported: 2026-12-29
source: code review
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-0034, BUG-1561
---

## Report
The host can produce a 513-row relationship snapshot which the guest accepts
as a complete 512-row update. When the missing host species sorts last, the
guest never gets its forced allied relationship. Another sort order can instead
exclude a native species. This is a capacity edge case.

## Root cause
mods/coop/social.cpp:128-141 reads up to 512 native records. In a non-Rivals
Creature session, flush_species_table_now at 3346-3391 appends the host species
if missing, sorts, and hands all rows to send_table at 218-231. The guest loop
at 3742-3766 stops at 512 and publishes the prefix while the Reader remains OK.
The 14,366-byte payload fits the current reliable fragmentation limit in
net/connection.h:80. The discrepancy occurs in the application codec.

## Fix
Open. Define a shared maximum including the synthetic row. Ensure same-version
peers round-trip all allowed rows, handle older readers explicitly and prevent
publication of an incomplete snapshot. Test both positions of the extra row.

## Verification
A native fixture supplied synthetic native records to the production flush
function and passed send_table output into the real MSG_SPECIES decoding block,
with identity creation mapping and no game or transport. With 511 native entries
plus a home key that sorts last, all 512 arrived and that key was allied.
With 512 plus the same key, 513 were sent, 512 accepted, 28 bytes unread and
the home entry absent. Reaching the native limit on a live planet is unverified.

## History
- 2026-12-29: Opened during the module review of main at c4c41e0d.
