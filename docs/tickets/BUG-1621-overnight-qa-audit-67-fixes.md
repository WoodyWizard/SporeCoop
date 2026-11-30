---
id: BUG-1621
title: Overnight QA audit (67 bugs across Core, Creations, Cell, Creature, Adventures, Tribe, Civ, and Space)
status: fixed
kind: bug
stage: All
reported: 2026-11-30
source: Overnight QA & Bug Hunt swarm (static analysis, disassembly, ASAN+UBSAN fuzzing, and live Wine lab probes)
role: both
versions: 0.8.2.8, 0.8.2.9
fixed_in: 0.8.2.10
branch: main
commits: 16d59090, 36e35964, 03196e53, 6ac0dbb9
tests: v0828_guards, rivals_tribe_pop_cap, rivals_tribe_polish, rivals_civ, rivals_creature, cell_rivals_wscale_fault, ui_privacy_i18n, space_rivals_rejoin_jump, make test
signature: 67 verified audit defects (2 P0 crashes CORE-01 0x0046C82A and RTS-01 o_Form 0x406EFF, 36 P1, 24 P2, 5 P3)
docs: docs/re/creations.md, docs/re/tribe.md, docs/re/space.md
related: BUG-1562 BUG-1564 BUG-1566 BUG-1568 BUG-1572 BUG-1580 BUG-1606 BUG-1616 BUG-1617 BUG-1618 BUG-1620
---

## Report
Comprehensive overnight read-only QA audit of SporeCoop `v0.8.2.9` combining historical defect mining (1,613 tickets), static/disassembly code review, 30,000+ iterations of ASAN+UBSAN decoder fuzzing, 3-player exploratory Rivals Wine probes, and targeted live Wine reproductions confirmed 67 defects (2 P0, 36 P1, 24 P2, 5 P3):
- 10 live Wine-reproduced hypothesis bugs: `CORE-01` (P0 crash at `0x0046C82A` from `BUG-1616` bypass on RLE unknown UFO/vehicle/building parts), `CORE-02` (permanent guest stranding in Galaxy Menu post-editor), `CORE-03` (Rivals slot-reuse state hijack & store contamination), `EARLY-04` (missing `WORLD_STATE` reset leaking wins onto new planet), `EARLY-07` (Neutral guest killing Host's recruited wild pack), `RTS-03` (Tribe Rivals slot-reuse tribe theft), `RTS-04` (Tribe Rivals save/reload wiping guest food), `RTS-06` (Civ Rivals disconnected guest capital losing R7 protection), `SP-03` (Space Rivals money split wiping guests to `$0`), and `CORE-06` (Streamer Mode IP leak).
- 3 live 3-player exploratory Rivals defects (`EXP-01..03`), 4 ASAN+UBSAN fuzzing NaN/Inf defects (`FUZZ-01..04`), and 50 high-confidence static/disassembly-verified bugs (including P0 `RTS-01` direct `tribe::o_Form` bypassing `form_species_recheck()` and `form_last_species()`).

## Root cause
Multiple domain-specific root causes verified per item across 4 work packages:
1. **Core / Creations / World / UI / Wire (`CORE-01..09`)**: `ensure_content()` bypassed unpatched RLE parts for non-creature `ModelKind`s even though `EditorRigblock::Load` only runs for creatures; `world.cpp:930` hardcoded `peer_needs_recovery = false` for non-Creature Rivals and recorded `g_peer_last_share` before `share_now` succeeded; `rivals::on_player_leave` left slot state populated; `game::air_culled_apply` / `air_reassert` lacked `creature_listed` + `readable` + erase; `coop_ui.cpp` copied raw IP into `D.addr_edit` and status strings; `net/buffer.h` used overflowing `pos_ + n > n_`.
2. **Early Stages & Adventures (`EARLY-01..20`)**: `adv_editor` pushed synced commits into native undo history and fell back to `UndoRoute::Native`; `cell_rivals` and `creature_rivals` lacked `kWorldChange` resets; `npc.cpp` / `creature_hp.cpp` ignored recruited pack ownership in Rivals; `creature_rivals::h_SocialMode` returned `0` instead of `4` for own-family recruitment; `social.cpp` `K_SOLO` and `nest.cpp` `on_eat` lacked Rivals/actor gating.
3. **Tribe & Civ RTS (`RTS-01..14`, `EXP-01..03`, `FUZZ-01..03`)**: `tribe_rivals.cpp` called `o_Form` directly, lacked `kPlayerLeave`, overwrote reclaimed food, ran Creature->Tribe pet capture behind `if (!tribe::active())`, and did not normalize fresh 3p hut tier or match guest tribes by invariant position; `civ_rivals.cpp` omitted `g_saved_nations` from R7 checks, returned `true` from inactive `hook_buy_influence`, and trusted client planner prices; `wire/tribe_anim.h` and `tribe_rivals_logic.h` accepted NaN/Inf floats.
4. **Space Stage (`SP-01..17`, `FUZZ-04`)**: `space_rivalry::host_apply(A_RIVALS)` cleared budgets without persisting `g_split_share` for roster guests; 4 jump/fly UI paths bypassed `can_jump_to_partner()`; `space_trade::make_cargo()` dereferenced `out` before `IsBadReadPtr` and lacked `.tick_off`; `space_rivals.cpp` skipped `ctx == 1` city sanitization, only relinquished `orig_home_star`, and did not defer emigration jumps on `hold_grants()`.

## Fix
Implemented across 4 commits on `main`:
- `16d59090`: Core, Creations, World-Share, Rivals Core, UI, Store, Editor Depth, and Wire (`CORE-01..09`) + unit tests in `tests/rivals_tests.cpp` and `tests/net_tests.cpp`.
- `36e35964`: Cell, Creature, Adventures, and Shared Adventure Editor (`EARLY-01..20`) + unit tests in `tests/cell_rivals_tests.cpp`, `tests/creature_rivals_tests.cpp`, and `tests/adv_editor_tests.cpp`.
- `03196e53`: Tribe & Civ Together/Rivals, 3-player fixes, and NaN fuzz fixes (`RTS-01..14`, `EXP-01..03`, `FUZZ-01..03`, rebased `mods/coop/net/messages.lock`) + unit tests in `tests/tribe_rivals_tests.cpp` and `tests/civ_rivals_tests.cpp`.
- `6ac0dbb9`: Space Stage Together/Rivals, Trade, Diplomacy, Allies, Finale, Squadron, and NaN fuzz fix (`SP-01..17`, `FUZZ-04`) + unit tests in `tests/space_rivals_tests.cpp`.

## Verification
- Full host test & lint suite: `make test` PASS (0 failures across `unit-net`, `unit-lab`, `unit-cpp`, `unit-lint`, `unit-tools`, `unit-symbols`, `unit-verdict`, `test-asan`, `test-tsan`, `unit-fuzz`; `static_guard_lint` 0 problems, `ratchet_lint` 0 problems).
- Official Wine lab regressions (`out/lab/20261130-100047` and `out/lab/20261130-100452`):
  - `v0828_guards`, `cell_rivals_wscale_fault`, `rivals_civ`, `rivals_creature`, `ui_privacy_i18n`, `rivals_tribe_pop_cap`, `rivals_tribe_polish`: all **PASS** (`out/lab/20261130-100047`).
  - `space_rivals_rejoin_jump`: **PASS** (47 s, `out/lab/20261130-100452`, after fixing `SP-17` guest save-name rename across Galaxy rejoin).
- Live Wine repro before/after verification (all 10 repro probes + 3-player Tribe & Civ Rivals probes):
  - Pre-fix FAIL: all 10 hypothesis bugs reproduced live (`CORE-01` `0xC0000005` at `0x0046C82A`, `CORE-02`, `CORE-03`, `EARLY-04`, `EARLY-07`, `RTS-03`, `RTS-04`, `RTS-06`, `SP-03`, `CORE-06`) plus `EXP-01..03`.
  - Post-fix PASS: all 10 repro probes verified `REPRODUCED=False` (0 faults, `CORE-01` UFO cleanly refused with `alive=True`, `CORE-02` recovered to Cell, `CORE-03`/`EARLY-04` clean, `EARLY-07` wild pack unharmed, `RTS-03` fresh tribe `000021CF`, `RTS-04` guest food `264` preserved, `RTS-06` capital kept `000021CD` and `in_npcrels=False`, `SP-03` `host=50000 bob=50000`, `CORE-06` `leaks=[]`) and 3-player Tribe & Civ Rivals probes `RESULT: OK` (`0 faults`).
