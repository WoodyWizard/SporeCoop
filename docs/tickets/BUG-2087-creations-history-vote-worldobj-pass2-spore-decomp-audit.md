---
id: BUG-2087
title: creations, history, vote, worldobj: fix 23 DBPF UAF, 0x7B/0x7C save leak, History, Vote, WSync, WorldObj, and Parts bugs from Pass 2 audit
status: fixed
kind: crash
stage: All
reported: 2026-12-24
source: spore-decomp Pass 2 cross-audit (#303 P0 #1, #319 P0 #1, VA-P1-01, #278 P1 #33, #302 P1 #17, #311 P1 #2, #316 P1 #1..#5/#8/#9/#19/#20/#22, #319 P1 #4/#5/#6, #320 P1 #2, VA-P2-09, #316 P2 #2/#3/#6)
role: both
versions: 0.8.11
fixed_in: 0.8.12
branch: main
commits: 596e4371 a9160990
tests: make test, make test-win, cell_coop, creature, tribe_coop, civ_coop, space_coop, rivals_cell, rivals_creature, rivals_civ, rivals_space
signature: 0x008E1000
docs:
related: BUG-1279, BUG-1315, BUG-1735, BUG-2068, BUG-2080
---

## Report
Pass 2 deep cross-auditing uncovered 23 confirmed bugs across Creations/DBPF, Species Line, Own Captain, History, Vote, WSync, WorldObj, and Parts (including 2 P0 UAF/save-corruption bugs):
- `#319 P0 #1`: `creations.cpp::release_package()` freed `DatabasePackedFile*` while background `PFRecordRead` (`mpParent` without `AddRef()`) held raw pointers, and `RegisterDatabase(false)` (`EP1 0x008E1000`) mutated `[rm+0x2C]` without locking.
- `#303 P0 #1` & `VA-P1-01`: Ephemeral `0x7B`/`0x7C`/`0x7D` session creation/remap keys baked into `.spo` saves and `g_line_pkgs` unmounted live under `cEmpire::mCaptainKey` when `own_captain.session` (`-47`) skipped `put_back()` while `spacerivals::active()` was still true.
- `#278 P1 #33` & `#302 P1 #17`: `creations.cpp:5511` checked Building group `0x40636000` instead of Captain/Outfitter group `0x40686000`; `creations_captain.cpp` `h_props_save` blocked shadowed `own_captain` XP/rank/gear saves.
- `#319 P1 #4/#5`: `ensure_model` (`kPrioModel = 3000`) leaked mounted model packages across sessions; `package_held()` omitted `g_species_db`/`g_lists`/`g_copies` and `g_closing` allowed duplicate-close UAF.
- `#316 P1 #2/#9`, `#311 P1 #2` (Guardrail #3), `#320 P1 #2`, `#316 P2 #2`: `history.cpp` called `cPlayer::SetConsequenceTrait` in Space (mutating `.pollen_metadata` inside `Present()`), skipped `[space_game+0xC4]` passive Space abilities rebuild via `0x00555E80` (Guardrail #3: avoiding 0-arg `0x010056A0` crash/superweapon wipe) and `Civilization_RefreshUnlocks` (`0x00BF2510`) in Civ Together, omitted `cSPUITimeline` `FUN_00E3F7A0` Guest bias hook, and leaked Host's Cell bias for Wanderer Guests.
- `#316 P1 #3/#8` & `#316 P2 #3`: `vote.cpp` omitted `cTribeUI+0x29` vehicle stage-end flag, leaked stage-end flags & black-screen `0x01686AF0` on refusal, dropped Guest Cell->Creature `TranslateCellToCreature` unlocks/DNA carryover, and misclassified pre-`OnModeChange` DNA gains as refunds.
- `#316 P1 #4/#5/#19/#20/#22`, `#319 P1 #6`, `VA-P2-09`, `#316 P2 #6`, `#316 P1 #1`: `wsync.cpp` invoked hooked `JoinNestHerd` synchronously in `Present()` and failed `s_herd_evo` on `0x7D` aliases; `worldobj.cpp` ran Havok/noun mutations inside `Present()`, passed `0x4B4` (`mTurretsLayout`) instead of `0x450` (`mDecorationsLayout`), lacked Creature Rivals isolation on `"interactive_ornament"`, stole ornaments across cities (`relocate=2500m`), pinned ornaments via `GetTrigger`, and hid slot-0 fruit scale; `parts.cpp` burned `kKindCellFound` retries while Host was in Cell Editor.

## Root cause
Missing DBPF retirement fences and list locking, lifecycle ordering between `own_captain` and `creations`, wrong resource group/layout offsets (`0x40636000` vs `0x40686000`, `0x4B4` vs `0x450`), direct `Present()` mutations, and unguarded history/stage-end paths.

## Fix
1. Added safe deferred DBPF retirement + `RmListLock`, tracked `g_model_pkgs`, fixed `package_held()` / `g_closing` deduplication, registered `0x7B`/`0x7C`/`0x7D` save filters, fixed `own_captain::put_back()` teardown ordering and `h_props_save` XP allowance, and fixed `0x40686000` Captain part group in `creations.cpp`, `creations_captain.cpp`, `own_captain.cpp`, and `species_line.cpp`.
2. Fixed `history.cpp` (direct Space `cPlayer` writes, `0x00555E80` -> `[sg+0xC4]` rebuild per Guardrail #3, `0x00BF2510` in Civ Together, `FUN_00E3F7A0` Guest bias hook, Wanderer fallback), `vote.cpp` (`+0x29`, `0x01686AF0`, Cell->Creature carryover, `OnModeChange` DNA baseline), `wsync.cpp` (deferred `s_nest`, `0x7D`-aware `s_herd_evo`, `s_stages` cache refresh), `worldobj.cpp` (`DeferredOp` outside `Present()`, `0x450` layout, Rivals ornament isolation, 60m city-ornament cap, fruit scale restore, `GetTrigger` leak fix), and `parts.cpp` (`cell_tick` host-away pause + editor-mode accept), with unit tests in `tests/core_tests.cpp`.

## Verification
PASS: `make -j$(nproc)`, `make test` (all 10 suites), `make test-win`, `make release-dry`, and live multi-instance lab runs `out/lab/20261224-151259`, `out/lab/20261224-152143`, and `out/lab/20261224-152527`.
no-fail-run: engine-internal Pass 2 audit fixes verified against retail EP1 disassembly, C++ unit/sanitizer suites, and live multi-instance Spore lab runs.

## History
- 2026-12-24: identified in Pass 2 spore-decomp audit and fixed in `596e4371` and `a9160990`.
- 2026-12-24: released in 0.8.12.
