---
id: BUG-2222
title: Same-pass Civ slot reuse cancels the leave cleanup that returns reserved gifts and clears prompts
status: open
kind: bug
stage: Civ
reported: 2026-12-29
source: Local lifecycle architecture review, December 29
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests: civ_departure.py (isolated source probe)
signature:
docs:
related: BUG-1929, BUG-2095, BUG-1533
---

## Report
In Civ Rivals, an editor-queued gift reserves 500 from the sender. If the recipient leaves and its slot is
filled again in the same receive pass, the abandoned reservation, a prompt and the old Influence cooldown
survive immediately after the lifecycle pump. With a pump between the events all three clear.

## Root cause
mods/coop/civ_rivals.cpp:2160-2185 places cancellation and pure slot bookkeeping inside a needs_game observer
at 2290-2291. The game-facing work is later in the same observer. mods/coop/session_glue.cpp:2092,1482 posts
both player events with game operations deferred. At mods/coop/lifecycle.h:289-295 a join removes the entire
pending leave for that slot. mods/coop/coop.cpp:1117-1118 pumps after the receive pass, so the refund helper
in civ_rivals_logic.h:2394-2409 never runs. The later trade sweep cannot restore the lost cancellation.

## Fix
Open. Split synchronous mod-only removal, cached refunds and capture of native cleanup into one departure
step. Defer only the captured native work and check the original nation identity before applying it. Keep the
generic stale-hook purge so delayed calls never act on the replacement.

## Verification
Compiled the production away-gift reservation, initial leave block, registration, cancellation helper and
lifecycle dispatch against mock prompt containers. Starting at 3000 with 500 reserved for slot 2, Leave(2),
Join(2), pump retained 2500, one gift, one prompt and cooldown 75. Joining slot 3 instead or pumping before
Join(2) restored 3000, cleared both queues and reset the cooldown to -100. This measures the cleanup boundary,
not a later trade or final native wealth.

## History
- 2026-12-29: Opened during architecture review of main at c4c41e0d.
