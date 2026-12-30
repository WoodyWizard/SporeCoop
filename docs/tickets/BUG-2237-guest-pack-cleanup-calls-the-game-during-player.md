---
id: BUG-2237
title: Guest pack cleanup calls the game during player event dispatch before the game phase
status: fixed
kind: bug
stage: Creature
reported: 2026-12-29
source: Local architecture review, December 29
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4b-exit
commits: f68309ca
tests: tests/npc_tests.cpp
switch: none (lifecycle phase-separation invariant; no gameplay behavior toggle)
signature:
docs:
related: BUG-1256, BUG-1533, BUG-2222, BUG-2223
---

## Report
A host processing a leave for the owner of a recruited Creature pack member calls the game removal routine
during player event dispatch. This breaks the phase separation required by lifecycle.h:172-187. A crash or
reentrancy failure was not required for the observation and has not been verified.

## Root cause
session_glue.cpp:2091-2098 dispatches a player leave via fire_player. lifecycle.h:345-354 calls fire with
game_ok=false. npc.cpp:6073-6090 registers npc.player with needs_game=false yet release_player_pack (7350-7395)
can immediately reach host_pack_remove_creature (1983-1996) and o_PosseRemove. The normal game phase starts
after update_receive at coop.cpp:1117-1118. The legacy direct path also needs review.

## Fix
Added `npc_logic::PendingPackRelease` and `npc_logic::PackReleaseQueue` in `mods/coop/npc_logic.h` and wired
`g_pending_pack_releases` (registered with `WORLD_STATE("npc.pending_pack_releases", ...)`) into
`mods/coop/npc.cpp`. `on_player_leave` and `release_player_pack` now perform pure mod-memory detachment of
`g_pack_owners`, `g_pack_rebind`, `g_flock_members`, and `g_guest_stance_mask`, capturing each departed
creature's `LiveRef` (`ptr`, `serial`, `noun`), world serial, and stance flags with zero game calls during
player event dispatch (`game_ok = false`). Native stance clears and `host_pack_remove_creature` execute in
the game phase via `LIFECYCLE_HOOK("npc.pack_release", kPlayerJoin | kPlayerLeave, -25, ..., true)`,
`npc::tick` (covering the legacy direct `core.player_events = off` path), and `on_session_end`, revalidating
Creature stage, world serial, `game::live` identity, and current pack ownership so same-pass slot reuse
still removes old members once without affecting a new owner.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan (`tests/npc_tests.cpp`); live Wine lab (`guest_pack_recruit`, `pack_editor_cap`) queued for integration pass.
switch: none (lifecycle phase-separation invariant; no gameplay behavior toggle)
- Pre-fix probe (`out/review-main-c4c41e0d/architecture/core/npc_phase.py` on `f94ac165`): `needs_game=0 leave=2 owner_before_pump=0 removals_before_pump=1 after_pump=1` (game removal ran before `pump_game()`).
- Pre-fix FAIL (`build/host/asan-ubsan/npc_tests` under ASan+UBSan): 7 FAILED in `deferred guest pack leave cleanup (BUG-2237)` across early game calls before `pump_game()`, same-pass slot reuse with re-recruit, recycled serial, world change, and legacy direct dispatch, while the non-owner leave control passed.
- Post-fix PASS (`f68309ca`, `build/host/asan-ubsan/npc_tests` under ASan+UBSan): `npc tests: all passed`, verifying ownership cleared before pump, zero game calls during `fire_player` and direct `on_player_leave`, at most one valid removal after `pump_game()` / `tick()`, same-pass `Leave(2) + Join(2)` preserving the new owner's packmate (and skipping removal if re-recruited), and zero removals on recycled serial or world change.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `python3 tools/ratchet_lint.py` (0 problems), `python3 tools/re_lint.py` (0 problems), `python3 tools/docs_lint.py` (0 problems), `python3 tools/labimpact.py --check`.

## History
- 2026-12-29: Opened during the architecture review of main at c4c41e0d.
- 2026-12-29: Fixed in `f68309ca` on `fix/l4b-exit` and verified with ASan+UBSan unit tests (`tests/npc_tests.cpp`).
- 2026-12-30: released in 0.8.16.
