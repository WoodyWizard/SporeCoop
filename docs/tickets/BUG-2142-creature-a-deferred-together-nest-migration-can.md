---
id: BUG-2142
title: Creature: a deferred Together nest migration can use the next occupant of a guest slot
status: fixed
kind: desync
stage: Creature
reported: 2026-12-29
source: Local follow-up review and isolated regression checks
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l5b-social
commits: 48c5ccc0
tests: tests/social_tests.cpp (test_bug2142_deferred_migrate_slot_reuse), tests/npc_tests.cpp (test_migration_sender)
signature:
docs:
related: BUG-2023, BUG-2014
---

## Report
In Creature Together, the host can apply an old guest's nest migration using a replacement guest's position. The host forwards the move to the remaining players and skips the replacement, who never initiated the move.

## Root cause
The host may wait up to 60 seconds for a nest to stream in (nest.cpp:1472-1481, 1691-1704). PendingMigrate and DeferredMigrateTask retain the numeric slot. Their resets cover the world and session, but neither handles a player leaving (nest.cpp:15-51, 386-397, 1838-1876). Session::drop_peer frees that slot, and alloc_id returns the first free one (net/session.cpp:307-318, 796-807, 985). The host resolves the current occupant's puppet or latest position during the retry (nest.cpp:1489-1508, coop.cpp:3429-3445). A nearby replacement passes that check. The relay skips the original slot (nest.cpp:599-601, 1552), and the host calls JoinNestHerd at line 1576.

## Fix
Bound waiting and detached Together nest migrations in `mods/coop/nest.cpp` to the requesting guest's per-slot participant incarnation (`MigrateSlotToken`: monotonic slot generation + `lifecycle::Ctx::join_serial`).

- Added portable `MigrateSlots`, `DeferredMigrateTask`, and `MigrateDispatchState` in `mods/coop/nest.cpp` and stored `owner` on `PendingMigrate`.
- Registered `LIFECYCLE_HOOK("nest.player", lifecycle::kPlayerJoin | lifecycle::kPlayerLeave, -88, ...)` and `PLAYER_STATE("nest.migration", ...)` to cancel matching waiting migrations and queued detached callbacks immediately on departure or slot reuse and report them in `player_life::held()`.
- Switched `queue_apply_migrate()` to per-task `sk_post_outside_frame` dispatch and validated `take_valid()` + `slots.matches()` at execution time, preserving other players' requests, host-originated relays (`from == 0`), and the original 60 s streaming and 2 s sender-wait timeouts.

## Verification
no-fail-run: unit FAIL -> PASS verified under ASan+UBSan against production `nest.cpp` migration state (`tests/social_tests.cpp`, `tests/npc_tests.cpp`); live 3-instance Wine lab guest-swap run queued for integration pass.
switch: none (unconditional participant-incarnation invariant on deferred Together nest migrations)
- Pre-fix FAIL (ASan+UBSan `build/host/asan-ubsan/social_tests`): `test_bug2142_deferred_migrate_slot_reuse()` aborted with `Assertion '!g_pending_migrate.active' failed` (exit 134) because slot 1 departure left A's waiting migration active.
- Post-fix PASS (`48c5ccc0`, ASan+UBSan): `social_tests: OK` and `npc tests: all passed`, verifying guest replacement before streaming, after scheduling detached initial and retry callbacks, join-only overwrite, replacement during the 2 s sender wait, survival of another player's waiting and detached requests, host-originated relays, 60 s streaming timeout expiry, and world/session teardown.
- Build and lint PASS: `make -j$(nproc)` (zero warnings with `-Werror`), `ratchet_lint.py` (0 problems), `re_lint.py` (0 problems), `docs_lint.py` (0 problems), `labimpact.py --check`, `msg_manifest.py check`, `refactor_oracle.py --verify` (PASS).

## History
- 2026-12-29: Opened from an isolated reproduction at c4c41e0d. Live gameplay remains unverified.
- 2026-12-30: Fixed in `48c5ccc0` on `fix/l5b-social` and verified with ASan+UBSan `social_tests`, `npc_tests`, and Windows cross-build.
- 2026-12-30: released in 0.8.16.
