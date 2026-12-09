---
id: BUG-1699
title: "32-bit Memory Leaks, Raw-Pointer ABA Maps, and Missing Lifecycle Resets (Space, Civ, Tribe, NPC, WorldObj)"
status: open
kind: bug
stage: All
reported: 2026-12-09
source: Post-v0.8.7 Static Cluster Audit (Auditor 4 - 32-bit memory & lifecycle cluster)
role: both
versions: 0.8.7
fixed_in:
branch:
commits:
tests: tests/core_tests.cpp, tests/space_tests.cpp, tests/civ_tests.cpp, tests/tribe_tests.cpp
switch: none
signature:
docs:
related: BUG-1658, BUG-1666, BUG-1667, BUG-1669, BUG-1676
---

## Report
Static cluster audit of v0.8.7 identified 6 unbounded/leaking state containers and raw-pointer ABA hazards across long 32-bit sessions and cross-save/planet transitions:
1. **[HIGH] `mods/coop/spacecoop.cpp:4061, 4480`:** `g_pending_place_objs[q.planet]` inserts into the map before checking `< 128` (allowing unbounded planet-key growth from spoofed/stale packets), and neither `g_pending_place_objs` nor `g_pending_monoliths` clears on `kWorldChange`.
2. **[HIGH] `mods/coop/civ.cpp:228, 1163, 3268, 3382, 5298`:** `g_wall_style_by_city`, `g_orn_sent`, and `g_name_anthem_sent` are keyed by raw `void* city` (ABA collision when Spore frees and reuses city memory across Space planets), and `civ.world` returns early on `c.from_stage == kSpace` without clearing them. Key by stable `game::object_id(city)` (or clear on planet/world change).
3. **[MED] `mods/coop/tribe.cpp:657`:** `g_social_snaps` grows without an upper cap during long Tribe sessions.
4. **[MED] `mods/coop/space_diplomacy.cpp:143`, `mods/coop/space_allies.cpp:1587, 2032`:** Deferred queues lack `world_epoch` tagging and bounded caps across star/save switches.
5. **[MED] `mods/coop/npc.cpp:828, 1365`:** `run_outside_frame` lambdas capture raw `void*` creature/object pointers instead of `game::LiveRef` (UAF if destroyed before callback runs).
6. **[MED] `mods/coop/worldobj.cpp:626`:** `g_tool_last_pos` is never pruned when objects expire or worlds change.

## Root cause
New v0.8.7 caches/queues were added without world-change resets, size bounds, or stable ID / `LiveRef` indirection.

## Fix
Pending.

## Verification
Pending.

## History
- 2026-12-09: opened from post-v0.8.7 static cluster audit.
