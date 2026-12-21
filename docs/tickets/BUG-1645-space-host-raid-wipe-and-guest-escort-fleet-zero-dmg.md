---
id: BUG-1645
title: "Space: Host joining a Guest's raided colony wipes all pirates, and Guest escort fleet is invisible and deals 0 damage"
status: fixed
kind: bug
stage: Space
reported: 2026-12-09
source: Pass 2 forensic audit of mods/coop/space_allies.cpp and mods/coop/squadron.cpp
role: both
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: d901576e, 476ccb62
tests: space_coop, space_play, tests/space_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-0084, BUG-1288
---

## Report
1. **Host joining a Guest's active colony raid destroys all pirate ships:** When Guest 1 is defending Guest 1's own raided colony and Host lands to help, all pirate/bomber ships instantly vanish on Guest 1's screen and Host sees an empty sky. (Guest helping Host and Guest 2 helping Guest 1 without Host both work.)
2. **Guest's allied escort fleet (`type == 3` posse, up to 5 ships + Mini-U) is invisible and deals 0 damage:** Whenever a Guest fights alongside Host or a Guest fleet leader, the Guest's escort ships are never shown to partners and their shots deal 0 damage to mirrored enemy UFOs (and mirrored enemy shots deal 0 damage to them).
3. **Minor combat scaling asymmetry:** When Guest 1 is fleet leader in Space Together, Guest 2's hits on NPC UFOs skip `party::player_hits_npc` damage scaling.

## Root cause
1. `mods/coop/space_allies.cpp:1592-1607` (`helper_raids`) skips spawning a local helper raid when `owner_here == true`, assuming `squadron` will mirror the raid owner's ships. However, when Host lands, `squadron.cpp:1431-1433` (`sync_role`) preempts fleet leadership to Host (`is_host()` always leads). Host has 0 raid ships, broadcasts an empty `MSG_UFO_STATE`, and Guest 1's `guest_state()` (`squadron.cpp:1234`) runs `destroy_mirror(u, false)` on every real pirate ship of Guest 1's raid!
2. `mods/coop/squadron.cpp:1226` keeps Guest `type == 3` posse ships locally without syncing them to the leader, and `h_TakeDamage` (`squadron.cpp:381-384, 401`) only sends `MSG_UFO_HIT` when `att == me` (dropping all hits where `att` is a Guest escort UFO) while blocking mirrored enemy shots against local ships.
3. `mods/coop/squadron.cpp:1496` (`apply_hit`) gates `party::player_hits_npc(dmg)` on `is_host()` instead of active fleet leader.

## Fix
- Updated `mods/coop/space_allies.cpp` (`own_raid_active_on()`, `helper_raids()`) and `mods/coop/squadron.cpp` (`guest_state()`, `is_mirroring_leader()`) so Host joining a Guest's actively raided colony no longer wipes the Guest's live pirate raid ships (`protect_own_raid` and `keep_live_fight`).
- Added Guest allied escort fleet (`type == 3` posse + Mini-U) visual mirroring over `K_ESCORT_STATE` (`102`) in `mods/coop/squadron.cpp` / `squadron.h` / `spacecoop.cpp` / `net/space_kinds.def` (`escort_tick()`, `on_escort_state()`), allowed Guest escort hits in `h_TakeDamage` (`is_own_posse(att)`), allowed mirrored enemy shots against local posse ships, and applied `party::player_hits_npc()` for any active fleet leader in `apply_hit()`.
- Switch: `fleet.guest_escorts` (`mods/coop/squadron.cpp`, default on).
- Verification scope: `tests/validate_tests.cpp` manifest update (`d901576e`) + `make test` + broad live SPORE-lab PASS (`out/lab/20261209-143934` `space_coop`, `space_play`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-143934 (space_coop, space_play).

## History
- 2026-12-09: opened from Pass 2 forensic Space audit.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
