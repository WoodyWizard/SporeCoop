---
id: BUG-2231
title: The world state marker row repeats the same twelve spots and never reaches later markers
status: open
kind: desync
stage: Tribe
reported: 2026-12-29
source: Local architecture review, December 29
role: guest
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-0740, BUG-1748
---

## Report
When more than twelve tracked Tribe markers remain eligible in a stable table, repeated snapshots omit every
marker after the first twelve. A late marker need not reach the guest even with no packet loss.

## Root cause
mods/coop/wsync.cpp:1738-1773 can track tables larger than the marker budget. r_marker at 1783-1804 scans from
the beginning every time and ignores the rest after kMarkerRows entries. The batching at 2100-2148 only splits
between rows, so it cannot recover those entries. The guest removal rule at 1897 already treats a full row as
possibly partial.

## Fix
Open. Specify snapshot completeness and page by stable key with bounded payloads. Have the receiver merge pages
for one generation and infer removal only after a complete set or an explicit deletion. Cover deletions,
reordered pages, session changes and exactly twelve entries.

## Verification
Compiled the production r_marker with simulated eligible spot records. Across 60 reads, all twelve of twelve
appeared every time. With thirteen, the last appeared zero times. Reversing the table moved the omission to the
original first record. This establishes the algorithmic limit, not how often a live game reaches it.

## History
- 2026-12-29: Opened during the architecture review of main at c4c41e0d.
