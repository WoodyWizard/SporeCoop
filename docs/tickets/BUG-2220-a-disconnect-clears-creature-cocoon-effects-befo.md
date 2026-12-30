---
id: BUG-2220
title: A disconnect clears Creature cocoon effects before deferred teardown can stop them
status: fixed
kind: bug
stage: Creature
reported: 2026-12-29
source: Local lifecycle architecture review, December 29
role: guest
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4b-exit
commits: 88f108a4
tests: tests/core_tests.cpp
switch: none (unconditional session/disconnect effect disposal invariant)
signature:
docs:
related: BUG-1714, BUG-1858, BUG-2095
---

## Report
With a live partner glow and shell in the same Creature world, a client disconnect clears both handles without
calling the stop or release operations. A normal Leave in that same world calls both operations for each
effect. The lifecycle residual report is empty on both paths.

## Root cause
mods/coop/session_glue.cpp:1403-1416 routes disconnect through end_session with game_ok=false at 1075-1083.
mods/coop/lifecycle.h:312-320 queues the game-dependent hook and immediately resets registered state. In
mods/coop/cocoon.cpp:287-329 the order -50 release_session_fx needs g_c and g_once, both cleared by reset_all
before the observer runs. Even the deferred remotes_end at session_glue.cpp:1004-1010 has already lost access
to these handles. The ordering on voluntary Leave still works.

## Fix
Added portable `cocoon::FxHandle`, `fx_in_world`, `release_fx_handle`, and `cocoon::FxDisposalQueue` in
`mods/coop/cocoon.h` and wired `g_pending_fx` into `mods/coop/cocoon.cpp`. Registered synchronous
`LIFECYCLE_HOOK("cocoon.session_extract", kSessionEnd | kWorldChange, -60, ..., false)` (and called the same
extraction from `reset_all()`) so active glow and shell handles are detached from `g_c` / `g_once` into
`g_pending_fx` before order-0 `LIFECYCLE_STATE` resets clear active gameplay state. Deferred
`cocoon.session_end_fx`, `cocoon.world_change_fx`, and `cocoon::tick` drain `g_pending_fx` once in a valid
game phase, checking current mode and world before calling `stop_world_effect` / `release_world_effect` and
dropping handles cleanly when the native world is already gone. Pending disposal is counted separately from
active cocoon state (`held_n()` vs `pending_fx` in `cocoon::status()`).

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan (`tests/core_tests.cpp`); live Wine lab (`cocoon_guest`) queued for integration pass.
switch: none (unconditional session/disconnect effect disposal invariant)
- Pre-fix probe (`out/review-main-c4c41e0d/architecture/lifecycle/cocoon_lifecycle.py` on `f68309ca`): `disconnect=0 stops=2 releases=2` vs `disconnect=1 stops=0 releases=0 held=0 residual=0`.
- Pre-fix FAIL (`build/host/asan-ubsan/core_tests` under ASan+UBSan): 8 FAILED in the BUG-2220 Disconnect teardown suite (`pending_fx.size() == 2`, `fx_glow.stops == 1 && fx_glow.releases == 1`, `fx_shell.stops == 1 && fx_shell.releases == 1`, Disconnect followed by Unload), while the voluntary Leave control passed.
- Post-fix PASS (`88f108a4`, `build/host/asan-ubsan/core_tests` under ASan+UBSan): `core_tests: all passed`, verifying voluntary Leave and Disconnect each produce 2 stops and 2 releases with both effects marked inactive (visual disappearance), zero early game calls before `pump_game()` on Disconnect, separate pending disposal counting with empty `left(kSession)`, safe repeat teardown, safe skip on world change before pump, and clean flush on Disconnect followed by immediate Unload.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `python3 tools/ratchet_lint.py` (0 problems), `python3 tools/re_lint.py` (0 problems), `python3 tools/docs_lint.py` (0 problems), `python3 tools/labimpact.py --check`.

## History
- 2026-12-29: Opened during architecture review of main at c4c41e0d.
- 2026-12-29: Fixed in `88f108a4` on `fix/l4b-exit` and verified with ASan+UBSan unit tests (`tests/core_tests.cpp`).
- 2026-12-30: released in 0.8.16.
