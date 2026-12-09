---
id: BUG-1662
title: "Tribe: Planner move/rotate existing tool shack unsynced, Rivals Guest Outfitter broken in host mode, and stance emote dropped"
status: open
kind: desync
stage: Tribe
reported: 2026-12-09
source: Pass 3 exhaustive unhooked-actions census of 0x00D0FCC0, 0x00D10840, 0x00D0C1B0, worldobj.cpp:560, designs.cpp:853
role: guest
versions: 0.8.6
fixed_in:
branch:
commits:
tests:
switch:
signature:
docs:
related: BUG-1642, BUG-1644
---

## Report
1. **Moving or rotating an existing tool shack in Tribe Planner (`0x00D0FCC0` -> `0x00D10840` / `0x00D10F90` / `0x00D0C1B0`):** `worldobj.cpp:560` (`tool_own`) skips already-known tools (`if (g_tool_base.count({l.p, l.id})) return false;`). Moving an existing shack > 2 m on Guest causes `wobj` to treat it as a mismatch, delete the moved shack, and recreate it at Host's old position. Moving <= 2 m or rotating (`0x00D0C1B0`) never syncs in either direction, and newly bought shacks also drop placement orientation.
2. **Tribe Rivals Guest Tribal Outfitter under `creature.mode host` (`0x53850BAE` -> `0x00CDCC90`):** `designs.cpp:853` (`h_EditorReturn`) clears `if (!species::own_mode()) g_oo_result = {};`. In Tribe Rivals under `creature.mode host`, Guest edits their rival tribe outfit locally, but it is never pushed to `species_line`, so Host and other Guests never see the updated outfit.
3. **Minor:** Tribe stance toggle cheer/threaten emote (`0x00CD7330` -> `BT_PostStimulus(0, 8)`) is dropped on Guest mirrors (`h_BTTick` skipped).

## Root cause
- `mods/coop/worldobj.cpp:560` ignores moved/rotated known tools.
- `mods/coop/designs.cpp:853` clears `g_oo_result` whenever `!species::own_mode()`, even in Tribe Rivals where Guest owns an independent tribe.

## Fix
Pending.

## Verification
Pending.

## History
- 2026-12-09: opened from Pass 3 exhaustive unhooked-actions census.
