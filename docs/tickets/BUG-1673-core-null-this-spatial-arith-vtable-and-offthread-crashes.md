---
id: BUG-1673
title: "Core & Combat: null-this crash in CreatureSocialMode, blind -0x34 spatial arithmetic in squadron, unchecked vtable derefs, and off-thread coop.designs"
status: fixed
kind: crash
stage: All
reported: 2026-12-09
source: Cluster A expansion audit of historical crash/null-deref tickets (BUG-1322, BUG-1544, BUG-1586, BUG-1589, BUG-1602, BUG-1619)
role: both
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: 40ce8d97, d6efb74c, 83de8e81, f9f4b22c, 67b50d7e
tests: unit, chaos_tribe, creature, tribe_coop
switch: none (v0.8.7 mega-patch cluster fix)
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
- Added null-`this` and dead-object guards before `social_mode()` / `a_RelGet` / `pack_member()` in `mods/coop/social.cpp` (`87a24c3f`).
- Added `shot_target_listed()` (cached `in_image` + `game::listed(t)`) before spatial offset arithmetic (`target - kLoco`) in `mods/coop/squadron.cpp` (`d6efb74c`).
- Added `vtable_ok()` readability checks on vtable pointers before `vcall<>` and null/readability guards in `tribe::members()` across `mods/coop/tribe.cpp`, `mods/coop/tribe_rivals.cpp` (`40ce8d97`), and `mods/coop/puppets.cpp` (`h_HoverFilter`, `385318f7`).
- Changed `coop.designs` command registration in `mods/coop/designs.cpp` (`83de8e81`) from `0` to `SK_CMD_OUTSIDE_FRAME`, and fixed `ReadRegionScope` SEH TLS root cache reset in `sdk/include/sporekit_game.hpp` + `mods/coop/coop.cpp` (`67b50d7e`).
- Switch: `fleet.shot_target_listed` (`mods/coop/squadron.cpp`, default on).
- Verification scope: `make test` + live SPORE-lab PASS (`out/lab/20261209-143934` `chaos_tribe`, `creature`, `tribe_coop`; `144554` `unit`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-143934 (chaos_tribe, creature, tribe_coop), out/lab/20261209-144554 (unit).

## History
- 2026-12-09: opened from Cluster A historical crash-pattern expansion audit.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
