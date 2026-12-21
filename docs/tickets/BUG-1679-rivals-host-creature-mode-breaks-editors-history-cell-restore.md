---
id: BUG-1679
title: "Rivals under creature.mode host: Guest Outfitter/Civ editors dead in species_line & civ_editors, per-player history/philosophy disabled, and Cell Rivals restore broken"
status: fixed
kind: bug
stage: All
reported: 2026-12-09
source: Cluster C expansion audit of species_line.cpp, civ_editors.cpp, space_allies.cpp, history.cpp, wsync.cpp, own_progress.cpp
role: guest
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: 1c3a1842, d6efb74c, 83de8e81, f9f4b22c
tests: rivals_history, rivals_designs_jump, rivals_cell, tests/history_rivals_tests.cpp, tests/species_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-1557, BUG-1565, BUG-1603, BUG-1662
---

## Report
Running Rivals with `creature.mode host` ("One creature for all") breaks three independent per-player Guest systems because they hard-gate on `species::own_mode()` / `!host_creature_mode()`:
1. **Rivals Guest Outfitter & Civ Building/Vehicle/Outfit Editor Sync 100% dead (`species_line.cpp:152, 337, 373`, `civ_editors.cpp:196, 264, 294`, `space_allies.cpp:942`):** `may_set()`, `own_ready()`, and `resolve()` reject/return empty when `!own_mode()`, `civ_editors.cpp` drops planner/Sporepedia/Outfitter queues, and `space_allies.cpp:942` skips Guest's `Stage::Civ` outfit on Space Rivals mirrors.
2. **Rivals Per-Player Consequence Cards, Space Philosophy & Mid-Game Picker disabled (`history.cpp:108, 258, 262, 277, 290, 469, 497` + `wsync.cpp:267`):** `own_on()` and `guest_owns()` return `false`, so Host never records Guest Tribe/Civ tallies, the F9 mid-game picker disappears, and `wsync` `s_stages` overwrites Guest's `cPlayer+0x10FC..+0x110C` cards with Host's every 0.5 s.
3. **Cell Rivals Guest food / spent-DNA persistence & restore broken (`own_progress.cpp:66, 90, 781`):** `active()` and `kAsk` bypass `wanted()` for `creature_rivals::use_own_progress()` but omit `cellsync::rivals_active()`, wiping rejoining Guest Cell progress under `creature.mode host` or `all.shared_dna != 2`.

## Root cause
- Per-player Rivals features are gated on `species::own_mode()` instead of `(species::own_mode() || rivals::config().any_rivals())` / `cellsync::rivals_active()`.

## Fix
- Added `line_allowed()` (`own_mode() || rivals::config().any_rivals()`) in `mods/coop/species_line.cpp` (`83de8e81`), enabled Civ Rivals Guest design/Sporepedia/Outfitter queueing in `mods/coop/civ_editors.cpp` (`1c3a1842`), and resolved partner Civ/Space outfits in `mods/coop/space_allies.cpp` (`resolve_partner_species()`, `d6efb74c`) under `creature.mode host`.
- Enabled per-player consequence cards, Space philosophy, and mid-game picker in Rivals even under `creature.mode host` in `mods/coop/history.cpp` (`own_on()`, `guest_owns()`, `83de8e81`).
- Enabled Cell Rivals `own_progress` persistence and `kAsk`/`kReport` restore via `cellsync::rivals_active()` in `mods/coop/own_progress.cpp` (`83de8e81`).
- Verification scope: `make test` + live SPORE-lab PASS (`out/lab/20261209-144554` `rivals_history`; `145728` `rivals_designs_jump`; `150122` `rivals_cell`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-144554 (rivals_history), out/lab/20261209-145728 (rivals_designs_jump), out/lab/20261209-150122 (rivals_cell).

## History
- 2026-12-09: opened from Cluster C mode-gate expansion audit.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
