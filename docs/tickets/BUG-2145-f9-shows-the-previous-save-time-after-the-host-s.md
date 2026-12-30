---
id: BUG-2145
title: F9 shows the previous save time after the host switches to another slot
status: fixed
kind: bug
stage: UI
reported: 2026-12-29
source: Local follow-up review, December 29
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4b-save
commits: 98fa9848
tests: tests/store_tests.cpp (test_f9_save_time_slot_binding_bug2145)
signature:
docs:
related: BUG-0864, BUG-2127, BUG-2144
---

## Report
After the host saves one world and opens another, the F9 session line can show saved just now for the second
world before any save of it has been observed.

## Root cause
StoreHost::after_save updates a single saved_at timestamp (player_store.h:855). Closing a world and opening a
different one leaves it in place. store::since_save reads that value without a slot check (store.cpp:41).
autosave::saved_line uses it directly (autosave.cpp:162), even after the autosave clock is restarted for a new
world. coop.cpp:2516 shows this string in the session header.

## Fix
Bound observed host save timestamps in `pstore::StoreHost` (`mods/coop/player_store.h`) to the full normalized
`<slot>/<planet>` identity (`saved_at_by_world`, bounded to 64 entries) and added `record_slot_save()`,
`saved_at_for()`, and `since_save(double now)`. `StoreHost::close_world()` and unreadable opens clear `saved_at`
to `-1.0`, while `open_world()` restores the matching slot's verified save timestamp (or `-1.0` when unsaved).
`StoreHost::after_save()` records the slot timestamp only for non-client, non-scenario saves whose full resolved
slot opened cleanly (preserving first named saves and hiding unresolved/unverified saves). `store::since_save()`
(`mods/coop/store.cpp`) returns `-1.0` in scenario mode or when no verified slot is open, and `autosave::saved_line()`
and `autosave::tick()` (`mods/coop/autosave.cpp`) guard negative ages instead of treating `-1.0` as `0.0`.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan compiling production `mods/coop/autosave.cpp`, `mods/coop/store.cpp`, and `pstore::StoreHost` (`tests/store_tests.cpp`); live Wine lab (`autosave_timer`, `autosave_milestone`) queued for integration pass.
switch: none (slot-binding invariant for displayed save age; no compatibility fallback needed)
- Pre-fix FAIL (`tests/store_tests.cpp` `test_f9_save_time_slot_binding_bug2145` under ASan+UBSan against pre-fix `StoreHost` / `store::since_save` / `autosave::saved_line`): `store_tests: 13 FAILED` across closed-world menu state, slot switch `game1/planet.spo` -> `game2/planet.spo` (leaking `saved just now (autosave on)`), direct raw-path switch `Game2` -> `Game3`, same-slot reopen after saving another slot, unresolved/client/scenario saves, scenario-mode hiding, and unreadable store `after_save`.
- Post-fix PASS (`98fa9848`, ASan+UBSan `build/host/asan-ubsan/store_tests`): `store_tests: all passed`, verifying no timestamp leak across same-planet slot switches (`game1/planet.spo` -> `game2/planet.spo`), same-slot reopen retention, first named save association, and hidden unverified/unresolved/scenario/unreadable ages.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `python3 tools/dep_cycles.py --forbid store.cpp:world.cpp` (`net_out_edges=0`, `store.cpp -> world.cpp` absent), `python3 tools/ratchet_lint.py` (0 problems), `python3 tools/re_lint.py` (0 problems), `python3 tools/docs_lint.py` (0 problems), and `python3 tools/labimpact.py --check`.

## History
- 2026-12-29: Opened during the follow-up review of main at c4c41e0d.
- 2026-12-29: Fixed on `fix/l4b-save` (`98fa9848`) and verified with ASan+UBSan `store_tests` and Windows cross-build.
- 2026-12-30: released in 0.8.16.
