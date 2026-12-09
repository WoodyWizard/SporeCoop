---
id: BUG-1641
title: "Civ Rivals: Guest 1 misses Guest 2 nation species, converted-specialty vehicle designs, and draft picks"
status: open
kind: desync
stage: Civ
reported: 2026-12-09
source: Pass 1 Guest-to-Guest audit of mods/coop/civ_rivals.cpp
role: guest
versions: 0.8.6
fixed_in:
branch:
commits:
tests:
switch:
signature:
docs:
related: BUG-1563, BUG-1590
---

## Report
In 3+ player Civ Rivals sessions, Host sees all guests' species, vehicle/building designs, and draft picks, and Guest 1 sees Host's and its own, but on Guest 1's screen Guest 2's nation has three visual/design gaps:
1. Guest 2's `cCivilization` species (`mSpeciesKey +0x268`) stays the original taken-over NPC alien species in diplomacy/comm screens and nation cards.
2. When Guest 2 converts its starting specialty or captures a different-specialty city without custom `species_line` vehicle designs, Guest 2's `cCultureSet` on Guest 1 is never populated with fallback designs, so mirrored vehicles spawn with `{0, 0, 0}` keys (`civ_guest.cpp:550-558`).
3. Vehicle/building designs picked by Guest 2 in the Civ Rivals winner draft (`SK_DRAFT_APPLY`) never reach Guest 1.

## Root cause
- `mods/coop/civ_rivals.cpp:696-800` (`guest_sync_own_species_and_designs`) and `:1794-1856` (`guest_sync_host_species`) update only `my_civ` (self) and `orig_player_civ()` (Host), never iterating other guest nations (`pid >= 1 && pid != my_id()`).
- `mods/coop/civ_rivals.cpp:1278, 1304-1305` (`apply_guest_perspective`) only calls `ensure_civ_vehicle_designs` when `i == my_id()` / `own`.
- `mods/coop/civ_rivals.cpp:3174` (`hook_draft_pick`) unicasts `SK_DRAFT_APPLY` only to `actor`, and `:3083, 3087` drops packets where `dm.target_pid != my_id()` and hardcodes `civ_of_player(my_id())`.

## Fix
Pending.
- Sync `species::key(pid, Stage::Civ)` and `species::design(pid, did)` + `ensure_civ_vehicle_designs` onto every assigned guest `cCivilization` on Guests (and strip them cleanly on save/restore).
- Broadcast `SK_DRAFT_APPLY` to all guests and apply to `civ_of_player(dm.target_pid)`.

## Verification
Pending.

## History
- 2026-12-09: opened from Pass 1 Guest-to-Guest audit of `mods/coop/civ_rivals.cpp`.
