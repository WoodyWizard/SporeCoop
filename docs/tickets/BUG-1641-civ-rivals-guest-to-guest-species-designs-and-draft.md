---
id: BUG-1641
title: "Civ Rivals: Guest 1 misses Guest 2 nation species, converted-specialty vehicle designs, and draft picks"
status: fixed
kind: desync
stage: Civ
reported: 2026-12-09
source: Pass 1 Guest-to-Guest audit of mods/coop/civ_rivals.cpp
role: guest
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: 1c3a1842, ef65d895
tests: rivals_civ, rivals_designs_jump, tests/civ_tests.cpp, tests/civ_rivals_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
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
- Extended `guest_sync_own_species_and_designs()` in `mods/coop/civ_rivals.cpp` (with `record_and_apply_species()` / `record_and_apply_design()`) to iterate all assigned guest players (`pid = 1..kMaxPlayers-1`), syncing `species::key(pid, Stage::Civ)`, custom designs, and `ensure_civ_vehicle_designs()` fallback vehicles onto every guest rival nation (and recording originals in `g_applied_species` / `g_applied_designs` for save-stripping).
- Changed `hook_draft_pick()` in `mods/coop/civ_rivals.cpp` to broadcast `SK_DRAFT_APPLY` via `rivals::broadcast_faction()` to all guests, and updated `on_faction_msg()` to apply drafted designs to `civ_of_player(dm.target_pid)` for any player (including Guest 1 <-> Guest 2 and Host).
- Verification scope: `make test` (existing `tests/civ_tests.cpp`, `tests/civ_rivals_tests.cpp`) + broad live SPORE-lab PASS (`out/lab/20261209-145728` `rivals_civ`, `rivals_designs_jump`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-145728 (rivals_civ, rivals_designs_jump).

## History
- 2026-12-09: opened from Pass 1 Guest-to-Guest audit of `mods/coop/civ_rivals.cpp`.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
