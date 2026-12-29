---
id: BUG-2152
title: Tribe Rivals credits the host for guest conquests after a session restart
status: open
kind: bug
stage: Tribe
reported: 2026-12-29
source: Local review of Tribe Rivals
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1548, BUG-1580, BUG-1776, BUG-1811
---

## Report
Rehost Tribe Rivals on the same planet after a guest conquers NPC villages. If the villages still carry their conquered flags, the host receives credit for all of them. The change can turn an unfinished race into a host victory.

## Root cause
The live conquest path records the actor in g_npc_rels (mods/coop/tribe_rivals.cpp:1743-1760). The session end hook at 5463-5473 runs reset_runtime, clearing both g_chronicle_npc_awarded and g_npc_rels (5410, 5431), including offline ownership. Rehosting ends the old session before starting a new one (session_glue.cpp:2272-2286).

The Tribe store callbacks at 4835-4899 restore village assignments and starter tools, but omit the conqueror of each NPC. In host_eval_tick at 4733-4737 every unclaimed conquered flag is assigned to player 0, even if the guest has reclaimed the correct village. This requests Chronicle points again and affects the majority decision at 4793-4794 and 4828-4830.

## Fix
Open. Keep conquest ownership and issued NPC rewards with the world, indexed by stable player key and NPC identity. Restore them before evaluating progress even if the guest has not yet rejoined. Preserve offline claims and rekey on adoption. For legacy data avoid assigning unknown ruins to the host or issuing a fresh reward from the initial scan alone.

## Verification
An isolated C++ probe used the production relation table, Tribe store callbacks, encoded and reparsed player store, reset operations, host conquest scan, Chronicle award gate and evaluate_stage_end. Five NPCs included one host conquest, two guest conquests and two free villages. The threshold was three.

- Before restart and after a guest-only reconnect, host and guest scores were 1 and 2, with no winner.
- After session reset and restoration of the same guest assignment, the same flags yielded 3 and 0, winner 0 and requests for 45 more host points. The next evaluation issued no further request. Repeating the reset triggered another 45.
- With no conquered flags after reset, both scores and requested points stayed at zero.

Village flags, roster and point delivery were simulated. Verify live by restarting hosting on the same planet with conquered ruins retained, rejoining the guest and checking both race panels and Chronicle totals. No native save file was opened.

## History
- 2026-12-29: Opened from the review of c4c41e0d with isolated controls.
