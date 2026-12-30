---
id: BUG-2147
title: Cell: a world reload reuses guest meal IDs and silently drops fresh food or editor spends
status: fixed
kind: desync
stage: Cell
reported: 2026-12-29
source: Local follow-up review and isolated regression checks
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l4-bal
commits: 380e4931
tests: tests/cell_tests.cpp
signature:
docs:
related: BUG-1707, BUG-2011, BUG-1249, BUG-0352
---

## Report
When a Cell host shares its save again in the same session, a guest can lose fresh meals and editor spends. The host treats each new meal number through the previous high point as a duplicate. Reloading both games still leaves a separate stale acknowledgement for editor spends. This affects shared progress. Rivals and Own Progress bypass the tested send paths.

## Root cause
The host can reshare a save without reloading its own world (coop_cmds.cpp:398-427, tools/tests/coop_cell_reload_join.py). A guest load triggers the local world change (coop.cpp:413-439). The cell.meals.world hook resets Meals, including its sequence counter (cellsync.cpp:1043-1055, cell_logic.h:155-181). On the host, the same hook runs only on its own world changes. It clears the meal maps but leaves g_spend_acked intact until a player leaves or the session ends (cellsync.cpp:2067-2079, 2732).

Food and editor spends use the same counter (cellsync_combat.cpp:81-96, cellsync.cpp:1993). The host rejects newer actions bearing old numbers before applying food or spend (cellsync.cpp:343-352, 2614-2622). Even after both world resets, spend_in still rejects spends under the previous spend acknowledgement (1867-1869). The host echoes its old numbers (cellsync_host.cpp:71-82, wsync.cpp:636-655), allowing the guest to discard its local pending amounts.

## Fix
Added `cell_logic::Meals::clear_pending()` (preserving monotonic `seq` while clearing `unacked`, and skipping 0 on 32-bit wrap in `Meals::sent`) in `mods/coop/cell_logic.h` and `spend_world_reset()` / `record_spend_ack()` in `mods/coop/cellsync.cpp`. Updated `cell.meals.world` (`world_change_meals`) to drop stale per-world pending food, unacked meals, pending/owed editor spends, and host food tx caches while keeping per-connection meal numbering (`g_meals.seq`) and host high-water marks (`g_food_ack`, `g_food_seen_meal`, `g_spend_acked`) on compatible per-connection lifetimes (reset on `on_session_end` and per-player on `on_player_leave`).

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan compiling production cellsync.cpp (`tests/cell_tests.cpp`); live Wine lab (`cell_reload_join`, `cell_food_ack_shared`) queued for integration pass.
switch: none (lifetime invariant fix aligning meal sequence and host ack watermarks per connection)
- Pre-fix FAIL (`2c3e3c70`, ASan+UBSan `build/host/asan-ubsan/cell_tests` `test_bug2147_cell_reload_meal_ids` compiling separate host and guest production `mods/coop/cellsync.cpp` instances): 9 FAILED across `guest_reload` (dropped fresh food and spend, staying at `204 / 5` instead of `208 / 8`), `both_reload` (dropped fresh editor spend, staying at `208 / 5` instead of `208 / 8`), and stale pending action drop / monotonic `seq` retention at world reset, while `editor` and `session_reset` controls passed.
- Post-fix PASS (`380e4931`, ASan+UBSan `build/host/asan-ubsan/cell_tests`): all BUG-2147 regressions and adjacent controls passed (`cell_tests: all passed`), covering `200 -> 204 / 5` baseline, pre-reload duplicate rejection, `guest_reload`, `both_reload` (including pre-reload stale spend rejection), `editor`, `session_reset`, post-reload `eat 2 / spend 3 / eat 2 -> 208 / 8` with duplicate no-op, and stale unacked/pending/owed drop on world reset.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `python3 tools/ratchet_lint.py` (0 problems), `python3 tools/re_lint.py` (0 problems), `python3 tools/docs_lint.py` (0 problems), and `python3 tools/msg_manifest.py check`.

## History
- 2026-12-29: Opened from isolated checks at c4c41e0d. No live game or transport run.
- 2026-12-30: Fixed in 380e4931 on fix/l4-bal; verified FAIL -> PASS with `tests/cell_tests.cpp` (ASan+UBSan) and Windows cross-build.
- 2026-12-30: released in 0.8.16.
