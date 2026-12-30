---
id: BUG-2223
title: Same-pass slot reuse can preserve a departed Creature cocoon while a new puppet is pending
status: fixed
kind: bug
stage: Creature
reported: 2026-12-29
source: Local lifecycle architecture review, December 29
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4b-exit
commits: 2d0bd2a2
tests: tests/core_tests.cpp
switch: none (unconditional slot-incarnation scoping of preserved cocoon state)
signature:
docs:
related: BUG-1714, BUG-2095, BUG-2220
---

## Report
If a cocooned Creature puppet is awaiting a silent replacement when its owner departs, the cocoon can survive
an immediate reuse of the same slot. The replacement's new puppet can be passed to wrap for the old occupant's
cocoon.

## Root cause
mods/coop/puppets.cpp:281-286 and 1145-1152 preserve cocoon state during a visual rebuild. On player leave,
session_glue.cpp:2092,2111 first posts the leave and then despawns. puppets.cpp:244 forwards r.relook to
cocoon::puppet_gone at cocoon.cpp:465-479, preserving the entry. The final removal is a deferred leave
observer at cocoon.cpp:303-313,328. A join for the same slot purges that observer before the pump at
lifecycle.h:289-295. An active entry can reach puppets.cpp:1075-1076 and cocoon.cpp:391-407, where a different
body enters wrap.

## Fix
Added portable `cocoon::SlotIncarnation` and `cocoon::SlotTable` in `mods/coop/cocoon.h` and wired per-slot
incarnation tracking (`Ctx::join_serial` with a monotonic fallback when `join_serial == 0`) into
`mods/coop/cocoon.cpp`. Replaced the replaceable `needs_game=true` `cocoon.player_leave` hook with
synchronous `LIFECYCLE_HOOK("cocoon.player_detach", kPlayerLeave | kPlayerJoin, -40, ..., false)` plus
deferred `LIFECYCLE_HOOK("cocoon.player_fx", kPlayerLeave | kPlayerJoin, 0, ..., true)`. On departure or
incarnation change, `detach_partner` synchronously extracts the old glow into `g_pending_fx` and erases
`g_c[id]`. `active()`, `editing()`, `back()`, and `puppet_gone()` check `g_slots.matches(id, owner_serial)`
and `can_preserve_relook(...)` so preserved relook state survives only a genuine same-occupant visual rebuild
and never crosses a departure or same-pass slot reuse.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan (`tests/core_tests.cpp`); live Wine lab (`cocoon_guest`) queued for integration pass.
switch: none (unconditional slot-incarnation scoping of preserved cocoon state)
- Pre-fix probe (`out/review-main-c4c41e0d/architecture/lifecycle/cocoon_lifecycle.py` on `f68309ca`): `separate=0 relook=1 active=1 new_wraps=1` vs `separate=1 relook=1 active=0 new_wraps=0` and `separate=0 relook=0 active=0 new_wraps=0`.
- Pre-fix FAIL (`build/host/asan-ubsan/core_tests` under ASan+UBSan): 7 FAILED in the BUG-2223 slot-incarnation suite across same-pass `Leave(1) + Join(1)` with `relook=true` (both explicit `join_serial` and fallback `0`), same-pass glow release with `relook=false`, and ghost-replacement `Join(1)` without prior `Leave(1)`, while intermediate-pump and same-player visual rebuild controls passed.
- Post-fix PASS (`2d0bd2a2`, `build/host/asan-ubsan/core_tests` under ASan+UBSan): `core_tests: all passed`, verifying zero wraps and single deferred glow stop/release on same-pass `Leave(1) + Join(1)` (with `relook=true`, `relook=false`, fallback serial `0`, and ghost-replacement `Join`), matching the intermediate-pump control while preserving cocoon wrap continuity during a genuine same-player visual rebuild.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `python3 tools/ratchet_lint.py` (0 problems), `python3 tools/re_lint.py` (0 problems), `python3 tools/docs_lint.py` (0 problems), `python3 tools/labimpact.py --check`.

## History
- 2026-12-29: Opened during architecture review of main at c4c41e0d.
- 2026-12-29: Fixed in `2d0bd2a2` on `fix/l4b-exit` and verified with ASan+UBSan unit tests (`tests/core_tests.cpp`).
- 2026-12-30: released in 0.8.16.
