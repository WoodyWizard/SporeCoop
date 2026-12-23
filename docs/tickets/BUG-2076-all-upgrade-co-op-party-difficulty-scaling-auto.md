---
id: BUG-2076
title: all: upgrade co-op party difficulty scaling (auto default from 2p, live setting, 250%/300% tiers, Cell/Tribe huts/Civ siege & convert/Space structures)
status: fixed
kind: feature
stage: All
reported: 2026-12-23
source: player feedback (difficulty too mild)
role: both
versions: 0.8.10.1
fixed_in: 0.8.10.2
branch: main
commits: f04b42b1
tests: make test
signature:
docs: docs/03-gameplay.md
related: BUG-1473, BUG-1816, BUG-1850
---

## Report
Players reported that co-op difficulty felt too mild and barely noticeable across stages.

## Root cause
Code audit of `party_difficulty_logic.h`, `settings_core.h`, and all 6 stages showed multiple compounding gaps:
1. `all.party_difficulty` defaulted to `k100` (100% solo balance = off), `auto` still returned `100%` for 2 players (`100 + 25 * max(0, players - 2)`), the setting was locked as `Scope::Session` (uneditable mid-campaign), and choices capped at `200%`.
2. Cell stage had zero `party_difficulty` scaling.
3. Tribe Together scaled only citizen-vs-citizen fights (`tribe.cpp`), leaving Main Huts and Tool Shacks (`tribe_rivals.cpp` `h_HutTD`/`h_ToolTD`) completely unscaled.
4. Civ Together `b_damage` and `h_TTakeDamage` scaled only `player_hits_npc` (leaving NPC sieges on player buildings/City Hall/turrets unscaled), and `h_Convert` (religious conversion) was completely unscaled.
5. Space Together scaled only UFO-vs-UFO (`squadron.cpp`), leaving planetary colony buildings, City Halls, and turrets (`spacecoop.cpp` `h_CombatantDamage`) unscaled.
6. Galactic Adventures `auto` used a mild `+15%` per extra captain (`2p=115%`) and lacked `250%`/`300%` tiers.

## Fix
1. Updated `mods/coop/party_difficulty_logic.h` and `mods/coop/settings_core.h`: changed `kDefaultChoice` to `kAuto`, upgraded `auto` to scale from 2 players (`1p=100%`, `2p=135%`, `3p=170%`, `4p=200%`), appended backwards-compatible `k250` (`250 %`) and `k300` (`300 %`) tiers (indices `5..6`, preserving `0..4`), switched `all.party_difficulty` to `Scope::Live`, added `scale_int_accum()` and `scale_cell_npc_hp()`, and enabled `active_for_role()` for Guests in Cell stage.
2. Closed all 5 stage gaps:
   - Cell (`cellsync_host.cpp`, `cellsync_combat.cpp`): Host scales newly tracked NPC combat cell HP (`hp >= 2`, skipping 1-HP food specks); Host and Guests scale NPC bite/chunk damage on their own avatar via `scale_int_accum()`.
   - Tribe (`tribe_rivals.cpp`): scaled Main Hut and Tool Shack damage symmetrically in Together mode (preserving the 1.25x Epic incoming cap).
   - Civ (`civ.cpp`): scaled NPC-on-player building, City Hall, and turret damage in `b_damage` and `h_TTakeDamage`, plus symmetric fractional scaling for religious conversion in `h_Convert`.
   - Space (`spacecoop.cpp`, `space_allies.h`): scaled planetary colony building, City Hall, and turret damage in `h_CombatantDamage` before `o_CombatantDamage` and `WC_DAMAGE` broadcast (without double-scaling UFOs or creatures).
   - Galactic Adventures (`adventure_logic.h`): upgraded `auto` to `+25%` per extra captain (`2p=125%`, `3p=150%`, `4p=175%`, max `200%`) and added `250%`/`300%` support.
3. Updated 5-language tooltips in `mods/coop/i18n.h`, `docs/03-gameplay.md`, `tools/tests/coop_party_difficulty.py`, and unit tests (`party_tests.cpp`, `validate_tests.cpp`, `npc_tests.cpp`, `adventure_tests.cpp`, `text_tests.cpp`).

## Verification
PASS: `make -j$(nproc)` (Windows `build/coop.dll`, 0 warnings) and full `make test` (`party_tests`, `validate_tests`, `npc_tests`, `adventure_tests`, `text_tests`, ASan/UBSan/TSan, fuzz, all linters).
no-fail-run: balance/scaling feature upgrade verified via full unit test suite and clean Windows DLL build.

## History
- 2026-12-23: opened from player difficulty feedback and implemented in `f04b42b1`.
- 2026-12-23: released in 0.8.10.2.
