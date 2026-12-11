---
id: BUG-1749
title: "Transitions & Rivals: Guest Tribe/Civ Graduation Bypass, Non-English F9 Next-Stage Toggle Breakage, and OOB Read in render_rivals_event"
status: fixed
kind: bug
stage: All
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, Core, Netcode, World, Creations & Save-Strip, Wave 1 + Wave 2 Verified)
role: both
versions: 0.8.7.2
fixed_in: 0.8.7.3
branch: main
commits: 74d67ba3
tests: make test, rivals_cell, rivals_creature, rivals_tribe, rivals_civ, rivals_space, adventure_duo, adv_editor
switch:
signature:
docs:
related: BUG-0794, BUG-1085, BUG-1158, BUG-1531, BUG-1551, BUG-1691
---

## Report
Independent source verification confirmed 3 stage-transition, localization, and Rivals wire-bounds bugs:
1. **[HIGH] `mods/coop/vote.cpp:956-958, 989, 1096-1165`, `mods/coop/designs.cpp:973-988` (`CN-11`):** In `vote.cpp::h_Submit()`, `req_stage_end` (L956-958) covers all three stage-graduation editors: Creature (`kTagStageEnd`), Tribe (`tribe_civ_editor`), and Civ (`designs::kShipEditor`). However, `stage_end` (L989) is defined ONLY for Creature (`mode == modes::kCreature && tag == kTagStageEnd`). When a Guest clicks the Tribe-to-Civ City Hall graduation editor or Civ-to-Space Spaceship editor in the host's world (`host_world_now() == Same`):
   - Line 1096 (`else if (stage_end && host_world_now() == Same)`) evaluates to `false`, skipping the Rivals catch-up timer, winner draft lock, and Host-led stage-transition gate.
   - Execution falls through to `designs::refuse_own_editor()` (L1133), which returns empty string (allowed) in Rivals (`designs.cpp:975`), in Tribe Together for `tribe_civ_editor` (`designs.cpp:979`), and in Civ Together for `kShipEditor` (`designs.cpp:983`).
   - Execution reaches the final `else` branch (L1159), posts `"edits a design"`, sets ready, and calls `o_Submit(req)`.
   In BOTH Together and Rivals, any Guest clicking Tribe-to-Civ or Civ-to-Space graduation enters the transition editor and advances to the next stage alone, breaking party synchronization and bypassing catch-up/draft/vote rules.
2. **[HIGH] `mods/coop/rivals.cpp:764-773, 1145-1158` (`CN-12`):** `rivals::on_message()` (`K_EVENT`, Host -> Guest) deserializes `ev.a` (`uint8_t`, 0..255) from the wire and passes it directly to `render_rivals_event()`. In `wire::rivals::E_RACE` when `b == 1`, `value > 0`, and `st == Stage::Tribe` (L766-767), `const auto& wp = g_state.race.players[a];` indexes `players[4]` with NO `valid_player(a)` (`a < 4`) check, performing an out-of-bounds memory read up to 251 `PlayerProgress` slots past the array.
3. **[MEDIUM] `mods/coop/vote.cpp:23-37, 1083-1089`, `mods/coop/coop.cpp:2637-2652`, `mods/coop/i18n.h:658-664` (`CN-23`):** `start_vote()` (L1083-1089) populates `g_vote.text` using `i18n::tr(" wants to move on to the Tribe stage")` / Civilization / Space, which resolves to localized Russian, Hungarian, Spanish, or Chinese text (`i18n.h:658-664`). However, `vote_next_stage()` (`vote.cpp:23-37`) scrapes hardcoded English substrings (`"Creature stage"`, `"Tribe stage"`, `"Civilization stage"`, `"Space stage"`) from `g_vote.text`. On every non-English Host, `vote_next_stage()` always returns `Stage::None`, completely disabling the F9 next-stage Rivals/Together toggle (`coop.cpp:2637-2652`) during stage-transition votes.

## Root cause
The guest stage-end gate in `vote.cpp:1096` was never widened from Creature-only `stage_end` to `req_stage_end` when Tribe/Civ graduation editors were added; `vote_next_stage()` derived semantic state by scraping localized display strings; and `render_rivals_event()` omitted `valid_player(a)` before indexing `g_state.race.players[a]`.

## Fix
- In `vote.cpp:1096`, gate guests on `req_stage_end && host_world_now() == host_world::HostWorld::Same`, scoping the `own_progress::active()` branch (L1121) to `mode == modes::kCreature` and emitting a stage-specific localized Together message (Tribe / Civilization / Space) at L1126.
- Add an explicit `rivals::Stage next_stage = rivals::Stage::None;` field to `Vote` (`g_vote`), set directly from the mode/editor check in `h_Submit()` / `start_vote()` (and cleared when a vote ends), and return `g_vote.next_stage` from `vote_next_stage()`.
- In `rivals.cpp:766`, guard `g_state.race.players[a]` with `if (st == Stage::Tribe && valid_player(a))` (and verify all other `players[...]` indexing sites in `render_rivals_event`).

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (16/16 live SPORE-lab multi-stage suite (20261210-200837, 20261210-201856), 0 faults).
- Unit tests in `tests/core_tests.cpp` and `tests/rivals_tests.cpp`:
  1. `render_rivals_event` with `ev.a = 4` and `ev.a = 255` under ASan/UBSan (no OOB read).
  2. `vote_next_stage()` under all 5 locales (`en`, `ru`, `hu`, `es`, `zh`).
- Live SPORE-lab check verifying Guest Tribe-to-Civ and Civ-to-Space graduation button is held during Rivals catch-up/draft and Together play until Host initiates the transition.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
