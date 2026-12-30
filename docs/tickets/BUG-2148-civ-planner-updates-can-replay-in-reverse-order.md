---
id: BUG-2148
title: Civ planner updates can replay in reverse order as the host closes a shared city
status: fixed
kind: bug
stage: Civ
reported: 2026-12-29
source: Post-release code review and isolated frame-order model
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l5b-buy
commits: e40cd7d5
tests: tests/civ_tests.cpp (test_bug2148_civ_planner_close_order)
signature:
docs:
related: BUG-1581, BUG-1726, BUG-1727, BUG-1782
---

## Report
Two edits of one shared capital by the same guest can reach the host in order and execute in reverse. A second building rotation that arrives on the first frame the host detects its planner is closed can be overwritten by the first one.

## Root cause
The guest sends a planner update on closing its planner after rotating a building (mods/coop/civ.cpp:1773-1799,1910-1920). While the host edits the same city, `host_apply_planner_sync` stores the first update in `g_held_planner_syncs` (5833-5842). The ordering check in `on_message` only checks `g_held.q` and explicitly excludes planner updates from the normal planner hold (6760-6783).

On the first frame with no open planner, `run_frame_phases` runs receive before stage ticks (coop_state.h:34,51 and coop.cpp:1117,1366). The second update can therefore run immediately (civ.cpp:6275-6283), then the stage tick drains the older update (4956,6249-6261). Both rotations pass the same ownership and building checks and reach the setter (5898-5904).

## Fix
Extracted `civlogic::HeldPlannerQueue<Msg>` into `mods/coop/civ_logic.h` and wired `g_held_planner_syncs` in `mods/coop/civ.cpp` to preserve per-city FIFO order across the closing frame while revalidating city identity and world epoch:

- `HeldPlannerQueue::should_defer(from_held, planner_holds_city, cref, cur_epoch)` defers incoming non-replay planner syncs whenever the host planner holds that city OR `has_pending_for(cref, cur_epoch)` finds an older queued sync for the same live city (`LiveRef` pointer, `serial`, `noun`) and `stage_epoch(modes::kCiv)`.
- In `host_apply_planner_sync`, overflow or invalid `LiveRef` rejects the update cleanly (`g_n.cmds_rejected++`) instead of falling through to execute out of order ahead of pending edits.
- `host_drain_held_planner_syncs()` delegates to `HeldPlannerQueue::drain(...)`, revalidating `h.epoch == cur_epoch` and `game::alive(h.city_ref)` before replaying each entry once in FIFO order with `from_held = true`.
- Preserved `PLAYER_STATE("civ.held_planner_syncs", ...)` cleanup and `clear_coop_tables()` clearing.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan in `tests/civ_tests.cpp` (`test_bug2148_civ_planner_close_order`) using production `coop_core::run_frame_phases`, `write_planner_sync`/`read_planner_sync`, and `civlogic::HeldPlannerQueue` across `-1`/`0`/`+1` closing-frame timings, multiple edits arriving on the closing frame (`90`, `180`, `270`), host switching planner directly from City A to City B, replaced city at the same address (`serial 11 -> 12`), changed world (`epoch 7 -> 8`), player departure, and queue-full overflow; live two-player Wine lab check of the closing frame queued for integration pass.
switch: none (unconditional per-city FIFO ordering invariant for deferred Civ planner syncs)
- Pre-fix FAIL (ASan+UBSan against pre-fix hold condition): `civ_tests` reported `9 FAILED` (controls `-1`, `+1`, replaced city, changed world, and `forget_player` passed; closing frame `timing == 0` reversed `90, 180` to `180, 90`, two edits on closing frame reversed `90, 180, 270` to `180, 270, 90`, and City A -> City B planner switch executed City A's second edit ahead of its queued first edit).
- Post-fix PASS (`e40cd7d5`, ASan+UBSan): `civ_tests: all passed`, `tribe_tests: all passed`, `store_tests: all passed`.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `ratchet_lint.py`, `re_lint.py`, `docs_lint.py`, `labimpact.py --check`, `msg_manifest.py check`, and `refactor_oracle.py --verify`.

## History
- 2026-12-29: Opened after the isolated check at c4c41e0d.
- 2026-12-30: Fixed in `e40cd7d5` on `fix/l5b-buy` and verified under ASan+UBSan `civ_tests` and Windows `-Werror` cross-build.
- 2026-12-30: released in 0.8.16.
