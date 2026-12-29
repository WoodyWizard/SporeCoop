---
id: BUG-2153
title: A temporary settings read failure can replace a saved world preset with defaults
status: open
kind: bug
stage: All
reported: 2026-12-29
source: Local systems review, December 29
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1502, BUG-1424, BUG-2122
---

## Report
A saved world with late join disabled and a player limit of two reopens with late join enabled and a limit of
four after a single failed settings read. The previous file is also replaced if the following write succeeds. No
lobby edits are needed.

## Root cause
mods/coop/settings.cpp:110-122 treats a failed open as if the file did not exist. The read loop also treats an
I/O failure as EOF. A valid world header is sufficient for settings_core.h:390-417 to accept an incomplete set
of values. settings.cpp:210-235 selects the resulting table, remembers the world as open, then writes and
broadcasts it. Subsequent ticks skip reloading this same key. Atomic replacement protects the write itself, not
its input.

## Fix
Open. Distinguish missing, loaded and temporarily unreadable files. Check for read errors and incomplete input
before committing to a table. Defer replacement, retain pending lobby edits and retry the read when possible.
Avoid broadcasting fallback rules as a successful load.

## Verification
A native probe ran the actual settings load, tick, save, parse and format code on temporary files. The profile
path and Windows replacement calls were mapped to temporary native paths. Starting with max_players=2 and
late_join=0, fail the first read open only, then allow the write. After two ticks a fresh read returned 4 and 1.
Simulating a read error after 20 bytes also persisted 4 and 1 and counted a successful load. A normal open kept
2 and 0, a genuinely new world started at 4 and 1. The injected errors model a transient failure. Windows
locking and live game timing were not exercised.

## History
- 2026-12-29: Opened during the systems review of main at c4c41e0d.
