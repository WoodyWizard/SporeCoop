---
id: BUG-2014
title: Rivals, Creature, Adventure: clear departed player slot during active Draft, cap DNA refund budget, and deduplicate nest migrations
status: fixed
kind: bug
stage: All
reported: 2026-12-22
source: Wave 1 DST (300k steps) & Wave 2 audit
role: host,guest
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: 9b6139ee
tests: make test, tests/rivals_tests.cpp, rivals_civ, adv_editor
signature:
docs:
switch: none (state-machine invariant fix and anti-exploit guards)
related: BUG-1641, BUG-1817, BUG-1989
---

## Report
Wave 1 Stateful Deterministic Simulation Testing (DST, 300k+ randomized steps under ASan+UBSan) and Wave 2 audit found five multiplayer slot/progression bugs:
1. `rivals_logic.h::State::clear_player_slot()` did not resolve an active Rivals Draft when the winner or a participant disconnected mid-draft, leaving the draft stuck or leaking the departed player's payout/slot to a newly joining player reusing that slot ID.
2. `civ_rivals.cpp` relied on local `draft_state().winner` instead of wire `DraftApplyMsg::winner_pid`, which desynced if the winner disconnected mid-draft.
3. `session_glue.cpp` allowed `kDnaAddRefund` without per-player refund budget/cooldown or stage gating, enabling repeated 10k DNA minting; `creature_rivals.cpp` also lacked the guest-side Creature Editor DNA guard matching the host.
4. `nest.cpp` did not rate-limit or deduplicate `kKindMigrate` per nest herd, allowing nest ping-pong floods.
5. `adv_editor.cpp` did not erase `g_host.history[id]` on player leave, leaking undo/redo history into a reused slot.

## Root cause
Player-leave cleanup did not reconcile active Rivals Draft state or `adv_editor` per-slot history, and DNA refund / nest migration wire handlers lacked per-player rate/budget caps.

## Fix
- Fixed `rivals_logic.h::State::clear_player_slot()` and `mods/coop/rivals.cpp` to cleanly resolve active drafts on winner/non-winner departure and clear all slot-scoped state; verified 0 invariant violations across 225k DST steps and added regression unit tests in `tests/rivals_tests.cpp`.
- Added `winner_pid` to `DraftApplyMsg` in `mods/coop/civ_rivals_logic.h` and `mods/coop/civ_rivals.cpp` so all peers agree on the draft winner even after mid-draft disconnect.
- Added per-player refund budget, cooldown, and stage checks on `MSG_DNA_ADD` in `mods/coop/session_glue.cpp` and matched the editor DNA guard on Guest in `mods/coop/creature_rivals.cpp`.
- Added per-herd `kKindMigrate` rate-limit/dedup in `mods/coop/nest.cpp` and `g_host.history.erase(id)` on leave in `mods/coop/adv_editor.cpp`.

## Verification
- FAIL before fix: Wave 1 DST immediately tripped invariant violation on `clear_player_slot()` during active Draft.
- PASS after fix: 225k-step ASan+UBSan DST (0 violations), `tests/rivals_tests.cpp`, `make test`, and live lab `out/lab/20261222-105725` (`rivals_civ`, `adv_editor`, `rivals_history`, `rivals_midgame_history`).

## History
- 2026-12-22: discovered by Wave 1 DST and Wave 2 audit; fixed and verified.
- 2026-12-22: released in 0.8.10.
