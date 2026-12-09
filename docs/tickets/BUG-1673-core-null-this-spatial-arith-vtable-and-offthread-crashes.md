---
id: BUG-1673
title: "Core & Combat: null-this crash in CreatureSocialMode, blind -0x34 spatial arithmetic in squadron, unchecked vtable derefs, and off-thread coop.designs"
status: open
kind: crash
stage: All
reported: 2026-12-09
source: Cluster A expansion audit of historical crash/null-deref tickets (BUG-1322, BUG-1544, BUG-1586, BUG-1589, BUG-1602, BUG-1619)
role: both
versions: 0.8.6
fixed_in:
branch:
commits:
tests:
switch:
signature:
docs:
related: BUG-1322, BUG-1544, BUG-1586, BUG-1589, BUG-1602, BUG-1619
---

## Report
Cluster A expansion of historical crash/null-deref patterns uncovered 5 unfixed sibling crash/memory-safety sites:
1. **Host null-`this` crash in `CreatureSocialMode` (`mods/coop/social.cpp:1495-1500, 361, 1233, 1440`):** `host_act` calls `social_mode(c)` -> `thiscall<int>(a_SocialMode, nullptr)` BEFORE checking `if (!c)`. Similarly `host_prompt_tick` (`L1440`) evaluates `pack_member`/`is_recruit_candidate`/`npc_impressed_for` before `if (!c)`, and `apply_success` (`L1233`) passes unchecked `game::avatar()` to `a_RelGet`.
2. **Blind `(uint8_t*)target - kLoco` spatial arithmetic (`mods/coop/squadron.cpp:458-475`):** Exact `BUG-1322` sibling: when a Space NPC ship shoots a non-UFO target (city hall, turret, building, creature), `target - 0x34` points into misaligned memory and invokes virtual calls (`object_alive`, `object_position`, `noun_id`).
3. **Unchecked vtable pointer dereferences before `vcall<>`:** `mods/coop/tribe.cpp:4067-4069, 4108`, `mods/coop/tribe_rivals.cpp:910-914, 990-993, 1143-1145`, and `mods/coop/puppets.cpp:398-399` check `IsBadReadPtr(obj, 4)` without verifying that `*(void**)obj` itself is readable (`skg::readable(*(void**)obj, slot_bytes)`).
4. **Null deref in `tribe::members(void* t)` (`mods/coop/tribe.cpp:134-143`):** Reads `F<void**>(t, kMembersOff)` with no null/readability guard.
5. **Off-thread game allocator/editor call (`mods/coop/designs.cpp:1012-1089`):** `coop.designs` is registered with `flags = 0` (`SK_CMD_ANY_THREAD`) instead of `SK_CMD_OUTSIDE_FRAME`, calling `GeneralAllocator::new_`, `Civ_SetDesign`, and `Editors::EditorRequest::Submit` from the background console thread.

## Root cause
- Missing null guards before `thiscall`/`vcall`, unverified spatial offset subtraction, and missing `SK_CMD_OUTSIDE_FRAME` flag.

## Fix
Pending.

## Verification
Pending.

## History
- 2026-12-09: opened from Cluster A historical crash-pattern expansion audit.
