---
id: BUG-2249
title: Defer nest::on_eat egg state and diplomacy mutations out of D3D9 Present
status: fixed
kind: bug
stage: Creature, Tribe
reported: 2026-12-31
source: YouTube playthrough audit (yZVymRQZivs)
role: both
versions: 0.8.16
fixed_in: 0.8.17
branch: fix-0817-creature
commits: 0595e510
tests: tests/npc_tests.cpp, make test
switch: nest.eat_outside_frame
signature: "eat_outside_frame"
docs:
related: BUG-2185
---

## Report
`nest::on_eat` performed live Spore engine mutations (`call_set_state` on `cEgg` and `ApplyEvent(7, sp_key, nullptr)` on the diplomacy manager) synchronously inside `D3D9::Present()` (W3-53 latent Present() bug).

## Root cause
Network messages are drained during `on_frame -> update_receive -> nest::on_message -> nest::on_eat` inside `D3D9::Present()`. Calling `cEgg::SetState` (`call_set_state`) and `cRelationshipManager::ApplyEvent(7, ...)` inside `Present()` violates the outside-frame mutation invariant (matching `BUG-2185` in `social.cpp` and `CC-04` in `dna.cpp`).

## Fix
- Added `COOP_FIX("nest.eat_outside_frame", "BUG-2249")` (default on) and pure `nest::deferred_egg_eat_valid(...)` in `mods/coop/nest.h`.
- Updated `nest::on_eat` in `mods/coop/nest.cpp` to post `apply_eat_deferred` via `sk_post_outside_frame` carrying a `game::LiveRef` for the egg (`kEggNoun = 0x02A034CD`), the captured `world_epoch`, `g_nest_defer_gen` (bumped on world change / session end), and the egg slot incarnation so stale callbacks are cleanly discarded if the egg or world changed before execution.
- Added unit tests in `tests/npc_tests.cpp`.

## Verification
- no-fail-run: live Wine reproduction and pass runs deferred to post-merge lab verification; pure-logic unit tests verified under ASan/UBSan (`tests/npc_tests.cpp`).
- Post-fix unit PASS: `make test` (`npc_tests`).

## History
- 2026-12-31: opened from YouTube playthrough audit (`yZVymRQZivs`, W3-53).
- 2026-12-31: fixed in `0595e510` on `fix-0817-creature`.
- 2026-12-31: released in 0.8.17.
