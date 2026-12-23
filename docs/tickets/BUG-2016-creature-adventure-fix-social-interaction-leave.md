---
id: BUG-2016
title: Creature, Adventure: fix social interaction leave/multi-guest/host_solo races (78% mutation score) and preserve party lives on leader handoff
status: fixed
kind: bug
stage: Creature, Adventure
reported: 2026-12-22
source: Wave 1 mutation testing & Wave 2 audit
role: host,guest
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: 283fc721
tests: make test, tests/social_tests.cpp, tests/adventure_tests.cpp, creature_social_prompts, adventure_shared, adventure_duo
signature:
docs:
switch: none (multiplayer race and leader-handoff state preservation fixes; always on)
related: BUG-1990
---

## Report
Wave 1 mutation testing (`social_logic.h` initially had only 3.3% mutation kill rate in `social_tests.cpp`) and Wave 2 multi-guest/handoff audit revealed five concurrency/state bugs:
1. `mods/coop/social.cpp` left stale entries in `g_pending` when a guest disconnected mid-social, lacked an `is_player` guard on social targets, allowed two guests interacting with the same NPC to race over `g_pre_holds` anchor/facing, and accepted `host_solo` social events without verifying a real recent host-away/handover return window or deduplicating `(player, species, event)`.
2. `mods/coop/adventure.cpp` wiped shared party lives and local downed/respawn state when a mid-run leader handoff occurred without `RestartPlayMode`.

## Root cause
`social.cpp` had no leave cleanup for `g_pending`, no per-NPC single-holder ownership in `g_pre_holds`, and no away-window/dedup gate on `host_solo`; `adventure.cpp` unconditionally cleared lives in `reset_guest_run_state()` even during seamless mid-run leader handoff.

## Fix
- Hardened `mods/coop/social.cpp`: erased `g_pending` entries on player leave, guarded `is_player`, enforced per-NPC ownership in `g_pre_holds` so multiple guests never fight over anchor/facing, and gated `host_solo` on a real host-away/handover return window + `(player, species, event)` deduplication.
- Expanded `tests/social_tests.cpp` across all `social_logic.h` branches, raising mutation kill score from 3.3% (2/60) to 78.3% (47/60).
- Preserved shared party lives and local downed/respawn state across mid-run leader handoff in `mods/coop/adventure.cpp` and added 2p/3p handoff unit tests in `tests/adventure_tests.cpp`.

## Verification
- FAIL before fix: mutation audit scored `social_logic.h` at 3.3% (2/60 killed) and uncovered missing guards on `g_pending`, `g_pre_holds`, `host_solo`, and leader handoff.
- PASS after fix: `social_logic.h` mutation score 78.3% (47/60 killed), `tests/social_tests.cpp`, `tests/adventure_tests.cpp`, `make test`, and live lab `out/lab/20261222-105725` (`creature_social_prompts`, `adventure_shared`, `adventure_duo`).

## History
- 2026-12-22: filed and fixed during Wave 1 mutation testing and Wave 2 audit.
- 2026-12-22: released in 0.8.10.
